// SPDX-License-Identifier: Apache-2.0
/**
 * @file thread_zero_check.cpp
 * @brief `threads = 0` is the physical cores in the process's CPU affinity mask, from each source:
 *        the C call, `blasius.toml` and `BLASIUS_THREADS`.
 *
 * A process per case, because configuration is process-wide and freezes at first use. The expected
 * count is worked out here from sysfs with its own few lines, apart from the library's, and the
 * affinity mask comes from the caller (`taskset -c 0-3`) or, for the sibling case, from this
 * program itself. Exit 77 skips: no Linux sysfs topology, or the machine has no SMT sibling to test.
 *
 * macOS has no affinity mask: there the expected count is the processor's own core count times the
 * number of processors, and there is no sibling case.
 *
 * Usage: blasius_thread_zero_check c_api|toml|env|siblings
 */
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <utility>

#include "blasius/blasius.h"

#ifdef __APPLE__
#include <sys/sysctl.h>
#else
#include <sched.h>
#endif

// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg): a command-line check whose report is printf-formatted
namespace {

constexpr int kSkip = 77;

#ifdef __APPLE__
/** @brief One sysctl number, or -1. */
int sysctlInt(const char* name) {
    int v = 0;
    std::size_t size = sizeof(v);
    return sysctlbyname(name, &v, &size, nullptr, 0) == 0 && v > 0 ? v : -1;
}

/** @brief The machine's physical cores, from the processor's own description; -1 when it gives none. */
int physicalCoresInMask() {
    const int cores = sysctlInt("machdep.cpu.core_count");
    const int packages = sysctlInt("hw.packages");
    return cores < 1 || packages < 1 ? -1 : cores * packages;
}
#else
/** @brief One sysfs number, or -1. */
int sysfs(int cpu, const char* file) {
    std::ifstream in("/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/topology/" + file);
    int v = -1;
    return (in >> v) ? v : -1;
}

/** @brief Distinct (package, core) pairs among the CPUs of the affinity mask; -1 when sysfs has no topology. */
int physicalCoresInMask() {
    cpu_set_t mask;
    CPU_ZERO(&mask);
    if (sched_getaffinity(0, sizeof(mask), &mask) != 0) { return -1; }
    std::set<std::pair<int, int>> cores;
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
        if (!CPU_ISSET(cpu, &mask)) { continue; }
        const int core = sysfs(cpu, "core_id");
        const int package = sysfs(cpu, "physical_package_id");
        if (core < 0 || package < 0) { return -1; }
        cores.emplace(package, core);
    }
    return static_cast<int>(cores.size());
}
#endif

/** @brief Whether `get` reports `expected`, with a line saying what was seen. */
int expect(int expected, const char* what) {
    const int got = blasius_get_num_threads();
    std::printf("%s: get=%d expected=%d\n", what, got, expected);
    return got == expected && got >= 1 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) { return 2; }
    const std::string c = argv[1];
#ifndef __APPLE__
    if (c == "siblings") {
        // Bind to CPU 0 and its SMT sibling: two CPUs, one core.
        std::ifstream in("/sys/devices/system/cpu/cpu0/topology/thread_siblings_list");
        int a = -1;
        char sep = 0;
        int b = -1;
        if (!(in >> a >> sep >> b) || (sep != ',' && sep != '-')) {
            std::puts("cpu 0 has no SMT sibling here: skipped");
            return kSkip;
        }
        cpu_set_t mask;
        CPU_ZERO(&mask);
        CPU_SET(a, &mask);
        CPU_SET(b, &mask);
        if (sched_setaffinity(0, sizeof(mask), &mask) != 0) { return kSkip; }
        if (blasius_set_threads(0) != BLASIUS_STATUS_OK) { return 1; }
        return expect(1, "siblings") == 0 && physicalCoresInMask() == 1 ? 0 : 1;
    }
#endif
    const int cores = physicalCoresInMask();
    if (cores < 1) {
        std::puts("no CPU topology: skipped");
        return kSkip;
    }
    if (c == "c_api") {
        if (blasius_set_threads(0) != BLASIUS_STATUS_OK) { return 1; }
        // Before first use the configuration holds it; the endpoint answers with the cores.
        return expect(cores, "c_api");
    }
    if (c == "toml") {
        if (blasius_set_config_text("threads = 0\n") != BLASIUS_STATUS_OK) { return 1; }
        return expect(cores, "toml");
    }
    if (c == "env") { return expect(cores, "env"); } // BLASIUS_THREADS=0, from the test's environment
    return 2;
}
// NOLINTEND(cppcoreguidelines-pro-type-vararg)
