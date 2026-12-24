// SPDX-License-Identifier: Apache-2.0
/**
 * @file thread_control.cpp
 * @brief The thread endpoint's setters, serving-runtime lookup, physical-core count and `fork()`
 *        handler (thread_control.hpp).
 */
#include "thread_control.hpp"

#include <algorithm>
#include <fstream>
#include <mutex>
#include <set>
#include <thread>

#if defined(__unix__) || defined(__APPLE__)
#include <dlfcn.h>
#include <pthread.h>
#endif
#ifdef __linux__
#include <sched.h>
#endif
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif

namespace blasius::detail {

void applyProcessWide(const ThreadControlState& tc, int count) {
    if (tc.process_set != nullptr) { tc.process_set(count); }
}

void applyOnThisThread(const ThreadControlState& tc, int count) {
    if (tc.accelerate_set != nullptr) {
        (void)tc.accelerate_set(accelerateThreading(count));
        return;
    }
    if (tc.thread_set != nullptr) { tc.thread_set(count); }
    // AOCL: libflame drops the first set on a cold thread, so ask first.
    if (tc.thread_get2 != nullptr) { (void)tc.thread_get2(); }
    if (tc.thread_set2 != nullptr) { tc.thread_set2(count); }
}

#if defined(__unix__) || defined(__APPLE__)

namespace {

/** @brief The entry points a provider's parallel regions go through: GCC-built, then LLVM/Intel-built. */
constexpr const char* kForkEntries[] = {"GOMP_parallel", "__kmpc_fork_call"};

/**
 * @brief The fork entry the provider imports: found in its own scope (it or its dependencies), or,
 *        for a provider that leaves it undefined (ArmPL `_mp`, which wants a preloaded runtime), in
 *        global scope.
 */
const char* providerForkEntry(void* handle) {
    if (handle != nullptr) {
        for (const char* entry : kForkEntries) {
            if (dlsym(handle, entry) != nullptr) { return entry; }
        }
    }
    for (const char* entry : kForkEntries) {
        if (dlsym(RTLD_DEFAULT, entry) != nullptr) { return entry; }
    }
    return nullptr;
}

} // namespace

ServingRuntime findServingRuntime(void* handle) {
    ServingRuntime out;
    const char* entry = providerForkEntry(handle);
    if (entry != nullptr) {
        // As the provider's own reference binds: on ELF global scope first, then its own; on macOS
        // the library it was linked with (two-level namespace), whatever is global.
        void* fork = nullptr;
#ifdef __APPLE__
        if (handle != nullptr) { fork = dlsym(handle, entry); }
        if (fork == nullptr) { fork = dlsym(RTLD_DEFAULT, entry); }
#else
        fork = dlsym(RTLD_DEFAULT, entry);
        if (fork == nullptr && handle != nullptr) { fork = dlsym(handle, entry); }
#endif
        Dl_info info{};
        if (fork != nullptr && dladdr(fork, &info) != 0 && info.dli_fname != nullptr) {
            out.path = info.dli_fname;
            out.base = info.dli_fbase;
            // The object itself, not a lookup through whatever else is mapped: RTLD_NOLOAD never loads.
            if (void* runtime = dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD); runtime != nullptr) {
                out.set = reinterpret_cast<void (*)(int)>(dlsym(runtime, "omp_set_num_threads"));
                out.get = reinterpret_cast<int (*)()>(dlsym(runtime, "omp_get_max_threads"));
                // The reference dlopen took is kept: the object is already mapped for the process's life.
            }
        }
    }
    if (out.set == nullptr) {
        // No fork entry found, or it names an object without the setter: a provider that carries its own
        // omp_* (a fixture, a static registration), then global scope.
        if (handle != nullptr) {
            out.set = reinterpret_cast<void (*)(int)>(dlsym(handle, "omp_set_num_threads"));
            out.get = reinterpret_cast<int (*)()>(dlsym(handle, "omp_get_max_threads"));
        }
        if (out.set == nullptr) {
            out.set = reinterpret_cast<void (*)(int)>(dlsym(RTLD_DEFAULT, "omp_set_num_threads"));
            out.get = reinterpret_cast<int (*)()>(dlsym(RTLD_DEFAULT, "omp_get_max_threads"));
        }
        Dl_info info{};
        if (out.set != nullptr && out.path.empty() && dladdr(reinterpret_cast<void*>(out.set), &info) != 0 && info.dli_fname != nullptr) {
            out.path = info.dli_fname;
            out.base = info.dli_fbase;
        }
    }
    return out;
}

void registerForkHandler() {
    static std::once_flag once;
    // The child has one thread, which may have to re-apply (a LLVM-family runtime resets its count
    // in the child); every other thread is gone.
    std::call_once(once, [] { (void)pthread_atfork(nullptr, nullptr, &bumpThreadGeneration); });
}

#else

ServingRuntime findServingRuntime(void* /*handle*/) { return {}; }
void registerForkHandler() {}

#endif

int countPhysicalCores(const std::vector<int>& cpus, const std::function<std::optional<std::pair<int, int>>(int)>& topology) {
    std::set<std::pair<int, int>> cores;
    int unknown = 0;
    for (const int cpu : cpus) {
        if (const auto t = topology(cpu)) {
            cores.insert(*t);
        } else {
            ++unknown;
        }
    }
    return std::max(1, static_cast<int>(cores.size()) + unknown);
}

namespace {

#ifdef __linux__
/** @brief One integer from a sysfs file, or nullopt. */
std::optional<int> sysfsInt(const std::string& path) {
    std::ifstream in(path);
    int v = 0;
    if (in && (in >> v)) { return v; }
    return std::nullopt;
}
#endif

} // namespace

int physicalCoresInAffinity() {
#ifdef __linux__
    cpu_set_t mask;
    CPU_ZERO(&mask);
    if (sched_getaffinity(0, sizeof(mask), &mask) == 0) {
        std::vector<int> cpus;
        for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
            if (CPU_ISSET(cpu, &mask)) { cpus.push_back(cpu); }
        }
        return countPhysicalCores(cpus, [](int cpu) -> std::optional<std::pair<int, int>> {
            const std::string base = "/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/topology/";
            const auto core = sysfsInt(base + "core_id");
            const auto package = sysfsInt(base + "physical_package_id");
            if (!core || !package) { return std::nullopt; }
            return std::pair{*package, *core};
        });
    }
#elif defined(__APPLE__)
    // macOS has no affinity mask: the physical cores of the machine.
    int n = 0;
    std::size_t size = sizeof(n);
    if (sysctlbyname("hw.physicalcpu", &n, &size, nullptr, 0) == 0 && n > 0) { return n; }
#endif
    return std::max(1, static_cast<int>(std::thread::hardware_concurrency()));
}

} // namespace blasius::detail
