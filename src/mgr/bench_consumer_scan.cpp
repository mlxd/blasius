// SPDX-License-Identifier: Apache-2.0
/**
 * @file bench_consumer_scan.cpp
 * @brief What the read-only Consumer scan costs: opens every
 *        shared object named on the command line (RTLD_LAZY | RTLD_LOCAL;
 *        ones that fail are skipped), then times a full scan and the skip
 *        check that replaces it when nothing was loaded or unloaded.
 *
 *     taskset -c 0 ./bench_consumer_scan /usr/lib/libfoo.so ...
 */
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg): a command-line tool whose report is printf-formatted
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <dlfcn.h>
#include <utility>
#include <vector>

#include "consumer_scan.hpp"

#ifdef __APPLE__
#include <mach-o/dyld.h>
#else
#include <link.h>
#endif

namespace {

#ifdef __APPLE__
std::size_t objectsMapped() { return _dyld_image_count(); }
#else
int countObject(dl_phdr_info* /*unused*/, std::size_t /*unused*/, void* data) {
    ++*static_cast<std::size_t*>(data);
    return 0;
}

std::size_t objectsMapped() {
    std::size_t objects = 0;
    dl_iterate_phdr(&countObject, &objects);
    return objects;
}
#endif

} // namespace

int main(int argc, char** argv) {
    std::size_t opened = 0;
    for (int i = 1; i < argc; ++i) {
        // NOLINTNEXTLINE(clang-analyzer-optin.taint.GenericTaint): opening the libraries named on the command line is the benchmark
        if (dlopen(argv[i], RTLD_LAZY | RTLD_LOCAL) != nullptr) { ++opened; }
    }
    const std::size_t objects = objectsMapped();

    using blasius::config::IndexWidth;
    namespace d = blasius::detail;
    const auto first_ns = d::rescanConsumersForBenchmark(); // includes building the routine-name index
    std::vector<std::uint64_t> full;
    full.reserve(51);
    for (int i = 0; i < 51; ++i) {
        full.push_back(d::rescanConsumersForBenchmark());
    }
    std::ranges::sort(full);

    constexpr int kSkips = 10000;
    const auto t0 = std::chrono::steady_clock::now();
    std::size_t found = 0;
    for (int i = 0; i < kSkips; ++i) {
        found += d::bypassesAt(IndexWidth::LP64).size();
    }
    const auto skip_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count() / kSkips;

    std::printf("objects mapped: %zu (opened %zu of %d named)\n", objects, opened, argc - 1);
    std::printf("bypasses found: lp64 %zu, ilp64 %zu\n", d::bypassesAt(IndexWidth::LP64).size(), d::bypassesAt(IndexWidth::ILP64).size());
    std::printf("first scan:     %.1f us\n", static_cast<double>(first_ns) / 1e3);
    std::printf("full scan:      min %.1f us, median %.1f us, max %.1f us (51 runs)\n", static_cast<double>(full.front()) / 1e3,
                static_cast<double>(full[full.size() / 2]) / 1e3, static_cast<double>(full.back()) / 1e3);
    std::printf("skipped scan:   %lld ns per request (%d requests)\n", static_cast<long long>(skip_ns), kSkips);
    return std::cmp_equal(found, -1) ? 1 : 0;
}
// NOLINTEND(cppcoreguidelines-pro-type-vararg)
