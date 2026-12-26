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
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <dlfcn.h>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <string>
#include <system_error>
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
    const std::vector<std::string> names(argv + 1, argv + argc);
    std::size_t opened = 0;
    for (const auto& name : names) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(name, ec) && dlopen(name.c_str(), RTLD_LAZY | RTLD_LOCAL) != nullptr) { ++opened; }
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

    const auto us = [](std::uint64_t ns) { return static_cast<double>(ns) / 1e3; };
    std::cout << std::fixed << std::setprecision(1) << "objects mapped: " << objects << " (opened " << opened << " of " << names.size()
              << " named)\n"
              << "bypasses found: lp64 " << d::bypassesAt(IndexWidth::LP64).size() << ", ilp64 " << d::bypassesAt(IndexWidth::ILP64).size()
              << '\n'
              << "first scan:     " << us(first_ns) << " us\n"
              << "full scan:      min " << us(full.front()) << " us, median " << us(full[full.size() / 2]) << " us, max " << us(full.back())
              << " us (51 runs)\n"
              << "skipped scan:   " << skip_ns << " ns per request (" << kSkips << " requests)\n";
    return std::cmp_equal(found, -1) ? 1 : 0;
}
