// SPDX-License-Identifier: Apache-2.0
/**
 * @file bench_stub_overhead.cpp
 * @brief Per-call dispatch overhead: a length-1 cblas_ddot through the
 *        stub against a direct call through the provider's own pointer.
 *
 * Run pinned to one core, e.g. `taskset -c 0 ./bench_stub_overhead`.
 * The provider is the test fixture (or argv[1], loaded with the
 * scipy-openblas32 preset). Reports the best of several rounds in
 * ns/call; the difference between the two lines is what the stub costs.
 */
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>

#include "blasius/blasius.h"
#include "dispatch_table.hpp"
#include "test_presets.hpp"

namespace {

using ddot_t = double(const int, const double*, const int, const double*, const int);

constexpr long kCallsPerRound = 20'000'000;
constexpr int kRounds = 7;

template <class Call>
double bestNsPerCall(Call&& call) {
    double best = 1e30;
    for (int round = 0; round < kRounds; ++round) {
        const auto start = std::chrono::steady_clock::now();
        double sink = 0.0;
        for (long i = 0; i < kCallsPerRound; ++i) {
            sink += call();
        }
        const auto stop = std::chrono::steady_clock::now();
        if (sink != static_cast<double>(kCallsPerRound) * 6.0) {
            std::cerr << "unexpected result " << sink << '\n';
            std::_Exit(2); // a benchmark giving up: nothing to clean up
        }
        best = std::min(best, std::chrono::duration<double, std::nano>(stop - start).count() / kCallsPerRound);
    }
    return best;
}

/** @brief One line of the report; @p difference writes the sign of a positive number too. */
void printCost(const char* what, double ns, bool difference = false) {
    std::cout << what << ": " << (difference ? std::showpos : std::noshowpos) << std::fixed << std::setprecision(3) << ns << " ns/call\n";
}

} // namespace

int main(int argc, char** argv) {
    namespace cfg = blasius::config;
    const char* lib = argc > 1 ? argv[1] : TEST_PROVIDER_LIB;

    auto& table = blasius::DispatchTable::instance();
    if (!table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, lib)).has_value()) {
        std::cerr << "cannot load provider '" << lib << "'\n";
        return 1;
    }
    auto* direct = table.lookup("cblas_ddot", cfg::IndexWidth::LP64).as<ddot_t>();
    if (direct == nullptr) { return 1; }

    static const double x[1] = {2.0};
    static const double y[1] = {3.0};

    // Warm the stub so its first-call resolution is not timed.
    (void)cblas_ddot(1, x, 1, y, 1);

    const double t_direct = bestNsPerCall([&] { return direct(1, x, 1, y, 1); });
    const double t_stub = bestNsPerCall([&] { return cblas_ddot(1, x, 1, y, 1); });

    printCost("direct call ", t_direct);
    printCost("weak stub   ", t_stub);
    printCost("stub cost   ", t_stub - t_direct, true);
    return 0;
}
