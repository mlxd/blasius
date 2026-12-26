// SPDX-License-Identifier: Apache-2.0
/**
 * @file bench_adapter_path.cpp
 * @brief Per-call cost of the Adapter paths.
 *
 * LAPACKE: LAPACKE_dlange_work through its stub,
 * the composite entry, the Adapter and its Fortran thunk, against a direct
 * call of the provider's Fortran dlange.
 *
 * CBLAS (ADR 0012 item 9): a length-1 cblas_ddot through its
 * stub, the composite entry and the CBLAS Adapter's wrapper, against a direct
 * call of the provider's Fortran ddot. There is no Level-1 fast path: this is
 * the cost of the existing composite path on the cheapest call there is.
 *
 * Run pinned to one core, e.g. `taskset -c 0 ./bench_adapter_path`.
 * The providers are the Fortran-only test fixtures. Reports the best of
 * several rounds in ns/call; the difference is what the Adapter route
 * adds (stub, composite, thread binding, the wrapper and, for LAPACKE, its
 * thunk).
 */
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <dlfcn.h>
#include <iomanip>
#include <iostream>

#include "blasius/blasius.h"
#include "dispatch_table.hpp"

namespace {

using fortran_dlange_t = double(const char*, const int*, const int*, const double*, const int*, double*, std::size_t);
using fortran_ddot_t = double(const int*, const double*, const int*, const double*, const int*);

constexpr long kCallsPerRound = 10'000'000;
constexpr int kRounds = 7;

/** @brief The best of kRounds rounds of kCallsPerRound calls, in ns/call; `call()` must return `expected` each time. */
template <class Call>
double bestNsPerCall(Call&& call, double expected = 1.0) {
    double best = 1e30;
    for (int round = 0; round < kRounds; ++round) {
        const auto start = std::chrono::steady_clock::now();
        double sink = 0.0;
        for (long i = 0; i < kCallsPerRound; ++i) {
            sink += call();
        }
        const auto stop = std::chrono::steady_clock::now();
        if (sink != static_cast<double>(kCallsPerRound) * expected) {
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

int main() {
    namespace cfg = blasius::config;
    auto& table = blasius::DispatchTable::instance();
    const cfg::ProviderConfig fixture{.lib_path = FORTRAN_PROVIDER_A, .prefix = "fxf_", .index_width = cfg::IndexWidth::LP64};
    if (!table.swap(fixture).has_value()) {
        std::cerr << "cannot load provider '" FORTRAN_PROVIDER_A "'\n";
        return 1;
    }
    void* handle = dlopen(FORTRAN_PROVIDER_A, RTLD_NOW | RTLD_NOLOAD);
    auto* direct = handle != nullptr ? reinterpret_cast<fortran_dlange_t*>(dlsym(handle, "fxf_dlange_")) : nullptr;
    if (direct == nullptr) { return 1; }

    static const double a[1] = {1.0};
    static double work[1] = {};
    const int one = 1;
    const char norm = 'M';

    // Warm the stub so its first-call resolution is not timed.
    (void)LAPACKE_dlange_work(102, 'M', 1, 1, a, 1, work);

    const double t_direct = bestNsPerCall([&] { return direct(&norm, &one, &one, a, &one, work, 1); });
    const double t_adapter = bestNsPerCall([&] { return LAPACKE_dlange_work(102, 'M', 1, 1, a, 1, work); });

    printCost("direct Fortran call ", t_direct);
    printCost("Adapter path        ", t_adapter);
    printCost("Adapter route cost  ", t_adapter - t_direct, true);
    dlclose(handle);

    // CBLAS: the fixture with Fortran BLAS, whose ddot returns sum + 1000 * 11.
    const cfg::ProviderConfig blas_fixture{.lib_path = FORTRAN_PROVIDER_BLAS_A, .prefix = "fxf_", .index_width = cfg::IndexWidth::LP64};
    if (!table.swap(blas_fixture).has_value()) {
        std::cerr << "cannot load provider '" FORTRAN_PROVIDER_BLAS_A "'\n";
        return 1;
    }
    void* blas_handle = dlopen(FORTRAN_PROVIDER_BLAS_A, RTLD_NOW | RTLD_NOLOAD);
    auto* direct_ddot = blas_handle != nullptr ? reinterpret_cast<fortran_ddot_t*>(dlsym(blas_handle, "fxf_ddot_")) : nullptr;
    if (direct_ddot == nullptr) { return 1; }
    static const double x[1] = {1.0};
    static const double y[1] = {1.0};
    constexpr double kExpected = 11001.0;
    (void)cblas_ddot(1, x, 1, y, 1);

    const double t_ddot_direct = bestNsPerCall([&] { return direct_ddot(&one, x, &one, y, &one); }, kExpected);
    const double t_ddot_composite = bestNsPerCall([&] { return cblas_ddot(1, x, 1, y, 1); }, kExpected);

    printCost("cblas_ddot n=1, direct Fortran ddot_ ", t_ddot_direct);
    printCost("cblas_ddot n=1, composite + Adapter  ", t_ddot_composite);
    printCost("CBLAS Adapter route cost             ", t_ddot_composite - t_ddot_direct, true);
    dlclose(blas_handle);
    return 0;
}
