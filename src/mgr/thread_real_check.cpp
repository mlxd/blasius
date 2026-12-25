// SPDX-License-Identifier: Apache-2.0
/**
 * @file thread_real_check.cpp
 * @brief The thread endpoint against real providers: a thread created after
 *        `set(3)` runs a level-3 call on 3 threads, counted by the threads that did CPU work.
 *
 * One process per case, because a provider's runtime is process-wide. The libraries come from the
 * arguments (CMake passes its `BLASIUS_TEST_*` cache variables); a case whose library is
 * missing exits 77, which CTest reports as skipped, with the reason on stdout. The Shipped
 * baseline case needs nothing and always runs.
 *
 * Usage: blasius_thread_real_check <case> [library [libomp | MKL layer]]
 *        case: baseline|scipy|openblas_openmp|openblas_libomp|openblas_libomp_fork|mkl|aocl
 */
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <dlfcn.h>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "blasius/blasius.h"
#include "blasius_test_nocore.h"
#include "dispatch_table.hpp"
#include "registry.hpp"

#ifdef __APPLE__
#include <mach/mach.h>
#endif

// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg,concurrency-mt-unsafe): a command-line check whose report is printf-formatted; dlerror and readdir are used from one thread
namespace {

namespace cfg = blasius::config;
constexpr int kSkip = 77;
constexpr int kThreads = 3;

/** @brief A skip, with its reason. */
int skip(const std::string& why) {
    std::printf("skipped: %s\n", why.c_str());
    return kSkip;
}

/** @brief A library path given as argument `index`, or empty when absent, empty or not a readable file. */
std::string library(char** argv, int argc, int index) {
    if (index >= argc || *argv[index] == '\0' || access(argv[index], R_OK) != 0) { return {}; }
    return argv[index];
}

#ifdef __APPLE__
/** @brief User plus system milliseconds per thread of this process, from the kernel's thread list. */
std::map<long, long> cpuTicks() {
    std::map<long, long> ticks;
    thread_act_array_t threads = nullptr;
    mach_msg_type_number_t count = 0;
    if (task_threads(mach_task_self(), &threads, &count) != KERN_SUCCESS) { return ticks; }
    for (mach_msg_type_number_t i = 0; i < count; ++i) {
        thread_identifier_info_data_t id{};
        thread_basic_info_data_t used{};
        mach_msg_type_number_t id_size = THREAD_IDENTIFIER_INFO_COUNT;
        mach_msg_type_number_t used_size = THREAD_BASIC_INFO_COUNT;
        if (thread_info(threads[i], THREAD_IDENTIFIER_INFO, reinterpret_cast<thread_info_t>(&id), &id_size) == KERN_SUCCESS &&
            thread_info(threads[i], THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&used), &used_size) == KERN_SUCCESS) {
            const auto ms = [](time_value_t t) { return (static_cast<long>(t.seconds) * 1000) + (t.microseconds / 1000); };
            ticks[static_cast<long>(id.thread_id)] = ms(used.user_time) + ms(used.system_time);
        }
        mach_port_deallocate(mach_task_self(), threads[i]);
    }
    vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(threads), count * sizeof(*threads));
    return ticks;
}
#else
/** @brief User plus system ticks per thread of this process (/proc/self/task/<tid>/stat). */
std::map<long, long> cpuTicks() {
    std::map<long, long> ticks;
    DIR* dir = opendir("/proc/self/task");
    if (dir == nullptr) { return ticks; }
    while (const dirent* e = readdir(dir)) {
        const long tid = std::strtol(e->d_name, nullptr, 10);
        if (tid <= 0) { continue; }
        std::ifstream in(std::string{"/proc/self/task/"} + e->d_name + "/stat");
        std::string line;
        std::getline(in, line);
        // The command name may hold spaces: fields restart after the last ')'.
        const auto close = line.rfind(')');
        if (close == std::string::npos) { continue; }
        std::istringstream rest(line.substr(close + 2));
        std::string field;
        long utime = 0;
        long stime = 0;
        for (int i = 3; rest >> field; ++i) { // field 3 is the state
            if (i == 14) { utime = std::strtol(field.c_str(), nullptr, 10); }
            if (i == 15) { stime = std::strtol(field.c_str(), nullptr, 10); }
        }
        ticks[tid] = utime + stime;
    }
    closedir(dir);
    return ticks;
}
#endif

/** @brief Run dgemm on the calling thread for about `seconds`. */
void gemmFor(double seconds) {
    const int n = 900;
    const std::vector<double> a(static_cast<std::size_t>(n) * n, 1.0);
    const std::vector<double> b(static_cast<std::size_t>(n) * n, 2.0);
    std::vector<double> c(static_cast<std::size_t>(n) * n, 0.0);
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    do {
        cblas_dgemm(101, 111, 111, n, n, n, 1.0, a.data(), n, b.data(), n, 0.0, c.data(), n);
    } while (std::chrono::steady_clock::now() < end);
}

/** @brief How many threads of this process did CPU work while `work` ran: at least a quarter of the busiest one's. */
template <class Fn>
int threadsThatWorked(Fn work) {
    const auto before = cpuTicks();
    work();
    const auto after = cpuTicks();
    long busiest = 0;
    std::map<long, long> delta;
    for (const auto& [tid, t] : after) {
        const auto it = before.find(tid);
        delta[tid] = t - (it != before.end() ? it->second : 0);
        busiest = std::max(busiest, delta[tid]);
    }
    int count = 0;
    for (const auto& [tid, d] : delta) {
        std::printf("  thread %ld: %ld ticks\n", tid, d);
        if (busiest > 0 && d * 4 >= busiest) { ++count; }
    }
    return count;
}

/**
 * @brief Wait until no thread of this process uses the CPU, for two seconds at most.
 *
 * OpenBLAS starts its threads when it is loaded, and each spins for about 0.1 s before it sleeps. On a busy
 * machine that is enough CPU time for a thread without work to count as one that worked.
 */
void waitUntilIdle() {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    long used = 0;
    do {
        const auto before = cpuTicks();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        used = 0;
        for (const auto& [tid, t] : cpuTicks()) {
            const auto it = before.find(tid);
            used += t - (it != before.end() ? it->second : 0);
        }
    } while (used > 1 && std::chrono::steady_clock::now() < end);
}

/** @brief Load `config` as the LP64 Slot's provider on the process-wide table. */
bool load(const cfg::ProviderConfig& config) {
    const auto status = blasius::toStatus(blasius::DispatchTable::instance().loadProvider(config));
    if (!blasius::ok(status)) {
        std::printf("could not load '%s': %s\n", config.lib_path.c_str(), blasius::to_string(status));
        return false;
    }
    return true;
}

/** @brief Set 3 and count the threads a level-3 call on a thread created afterwards uses. */
int checkThree(const char* what) {
    if (blasius_set_num_threads(kThreads) != BLASIUS_STATUS_OK) { return 1; }
    waitUntilIdle();
    int workers = 0;
    std::thread caller([&] { workers = threadsThatWorked([] { gemmFor(0.6); }); });
    caller.join();
    const auto info = blasius::DispatchTable::instance().slotInfo(cfg::IndexWidth::LP64);
    std::printf("%s: %d threads did CPU work (expected %d); thread_control=%d serving runtime='%s'\n", what, workers, kThreads,
                static_cast<int>(info.thread_control), info.serving_runtime.c_str());
    return workers == kThreads ? 0 : 1;
}

/** @brief A provider by path and Symbol mangling, with the facts a preset would state. */
cfg::ProviderConfig provider(const std::string& path, const char* prefix, const char* suffix, blasius::presets::ThreadControl family,
                             blasius::presets::OpenMpFamily omp) {
    cfg::ProviderConfig c{.lib_path = path, .prefix = prefix, .suffix = suffix, .index_width = cfg::IndexWidth::LP64};
    c.thread_control = family;
    c.openmp_family = omp;
    return c;
}

/** @brief What an OpenBLAS says it was built with: 0 no threads, 1 pthreads, 2 OpenMP; -1 when it can't be asked. */
int openblasParallel(const std::string& path) {
    void* lib = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    void* fn = lib != nullptr ? dlsym(lib, "openblas_get_parallel") : nullptr;
    return fn != nullptr ? reinterpret_cast<int (*)()>(fn)() : -1;
}

/** @brief Whether `text` contains `part`. */
bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

} // namespace

int main(int argc, char** argv) {
    namespace presets = blasius::presets;
    if (argc < 2) { return 2; }
    const std::string c = argv[1];

    if (c == "baseline") {
        // The Shipped baseline: always present, whatever threading variant this build made.
        const auto candidates = blasius::providers::shippedBaselineCandidates(cfg::IndexWidth::LP64);
        if (candidates.empty()) { return skip("this build has no Shipped baseline"); }
        if (!load(candidates.front())) { return 1; }
        const auto info = blasius::DispatchTable::instance().slotInfo(cfg::IndexWidth::LP64);
        if (info.thread_control_mode == blasius::ThreadControlMode::None) { return skip("the serial Shipped baseline has no threads"); }
        return checkThree("shipped baseline");
    }
    if (c == "scipy") {
        const auto lib = library(argv, argc, 2);
        if (lib.empty()) { return skip("BLASIUS_TEST_SCIPY_OPENBLAS names no scipy-openblas library"); }
        if (!load(provider(lib, "scipy_", "", presets::ThreadControl::Openblas, presets::OpenMpFamily::None))) { return 1; }
        return checkThree("scipy-openblas (pthreads)");
    }
    if (c == "openblas_openmp" || c == "openblas_libomp" || c == "openblas_libomp_fork") {
        const auto lib = library(argv, argc, 2);
        if (lib.empty()) { return skip("BLASIUS_TEST_OPENBLAS_OPENMP names no OpenMP-built OpenBLAS"); }
        const bool libomp = c != "openblas_openmp";
        if (libomp) {
            // The mixed-runtime case: a GCC-built provider whose GOMP_* entries bind to LLVM libomp, which
            // the Consumer (here, this program) has made global before the provider opens.
            const auto omp = library(argv, argc, 3);
            if (omp.empty()) { return skip("BLASIUS_TEST_LIBOMP names no LLVM libomp"); }
            if (dlopen(omp.c_str(), RTLD_NOW | RTLD_GLOBAL) == nullptr) { return skip(std::string{"cannot load libomp: "} + dlerror()); }
        }
        if (!load(provider(lib, "", "", presets::ThreadControl::Openblas, presets::OpenMpFamily::Gnu))) { return 1; }
        const auto info = blasius::DispatchTable::instance().slotInfo(cfg::IndexWidth::LP64);
        if (info.thread_control != blasius::ThreadControlKind::OpenMP && openblasParallel(lib) != 2) {
            return skip("BLASIUS_TEST_OPENBLAS_OPENMP names an OpenBLAS built without OpenMP: " + lib);
        }
        if (info.thread_control != blasius::ThreadControlKind::OpenMP) {
            std::printf("expected the OpenMP family, got %d\n", static_cast<int>(info.thread_control));
            return 1;
        }
        if (libomp && !has(info.serving_runtime, "libomp")) {
            std::printf("expected libomp to serve the provider, got '%s'\n", info.serving_runtime.c_str());
            return 1;
        }
        if (!libomp && !has(info.serving_runtime, "libgomp")) {
            std::printf("expected libgomp to serve the provider, got '%s'\n", info.serving_runtime.c_str());
            return 1;
        }
        if (c != "openblas_libomp_fork") { return checkThree(libomp ? "OpenBLAS OpenMP on LLVM libomp" : "OpenBLAS OpenMP on libgomp"); }

        // In an atfork child of a libomp-served provider the count is the requested one: libomp resets
        // it in the child, and the child's next call through BLASius puts it back.
        if (checkThree("OpenBLAS OpenMP on LLVM libomp (before fork)") != 0) { return 1; }
        void* runtime = dlopen(info.serving_runtime.c_str(), RTLD_NOW | RTLD_NOLOAD);
        auto* maxThreads = runtime != nullptr ? reinterpret_cast<int (*)()>(dlsym(runtime, "omp_get_max_threads")) : nullptr;
        if (maxThreads == nullptr) { return 1; }
        std::fflush(stdout);
        const pid_t pid = fork();
        if (pid < 0) { return 1; }
        if (pid == 0) {
            blasius_test_no_core_dumps();
            // A small call: the hook runs on entry, whatever the work.
            const double x[2] = {1.0, 2.0};
            (void)cblas_ddot(2, x, 1, x, 1);
            const int seen = maxThreads();
            std::printf("fork child: omp_get_max_threads=%d (requested %d)\n", seen, kThreads);
            std::fflush(stdout);
            _exit(seen == kThreads ? 0 : 1);
        }
        int wstatus = 0;
        if (waitpid(pid, &wstatus, 0) != pid) { return 1; }
        return WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0 ? 0 : 1;
    }
    if (c == "mkl") {
        const auto lib = library(argv, argc, 2);
        if (lib.empty()) { return skip("BLASIUS_TEST_MKL_RT names no libmkl_rt"); }
        const char* layer = argc > 3 ? argv[3] : nullptr;
        const auto omp = layer != nullptr && std::string{layer} == "GNU" ? presets::OpenMpFamily::Gnu : presets::OpenMpFamily::Intel;
        if (!load(provider(lib, "", "", presets::ThreadControl::Mkl, omp))) { return 1; }
        return checkThree(layer != nullptr ? (std::string{"MKL "} + layer).c_str() : "MKL");
    }
    if (c == "aocl") {
        const auto lib = library(argv, argc, 2);
        if (lib.empty()) { return skip("BLASIUS_TEST_AOCL_LIBFLAME names no AOCL libflame"); }
        if (!load(provider(lib, "", "", presets::ThreadControl::Aocl, presets::OpenMpFamily::Llvm))) { return 1; }
        return checkThree("AOCL BLIS + libflame");
    }
    return 2;
}
// NOLINTEND(cppcoreguidelines-pro-type-vararg,concurrency-mt-unsafe)
