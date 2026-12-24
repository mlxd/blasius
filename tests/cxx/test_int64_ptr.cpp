// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_int64_ptr.cpp
 * @brief The 64-bit pointer overloads of blasius.hpp (ADR 0002): an ILP64 LAPACKE routine takes its
 *        index-integer pointers as `long*` and as `long long*`, with no cast, and forwards them
 *        without a copy (the pivots land in the caller's own array).
 *
 * Built once per header configuration (CMake defines TEST_CONFIG and the
 * switches):
 *
 *   default              LAPACKE_dgesv_64 and blasius_LAPACKE_dgesv_64
 *   ilp64                BLASIUS_ILP64: the unsuffixed LAPACKE_dgesv as well
 *   int64_long_long      BLASIUS_INT64=long long (int64_t's spelling on macOS)
 *   prefixed             BLASIUS_PREFIXED: blasius_LAPACKE_dgesv_64 only
 *   name_macros          BLASIUS_FORCE_NAME_MACROS + BLASIUS_ILP64: the
 *                        compilers-without-asm-labels path
 *
 * The compile-time half is the static_asserts: which pointer types each
 * spelling accepts, and that the exact type still resolves (no ambiguity with
 * the C declaration). The run-time half solves a 2x2 system on the Shipped
 * baseline. On macOS the default configuration is
 * the one where int64_t is `long long`.
 */
#include <climits>
#include <cmath>
#include <cstdio>
#include <type_traits>

#include "blasius/blasius.hpp"

#ifndef TEST_CONFIG
#error "TEST_CONFIG names the header configuration"
#endif

static_assert(sizeof(long) == 8 && sizeof(long long) == 8, "the pointer overloads need both spellings to be 64 bits");

// Which spelling blasius_int64 is, so the test exercises what it claims.
#if defined(BLASIUS_INT64)
static_assert(std::is_same_v<blasius_int64, long long>);
#elif defined(__APPLE__)
static_assert(std::is_same_v<blasius_int64, long long>, "macOS: int64_t is long long");
#else
static_assert(std::is_same_v<blasius_int64, long>, "Linux: int64_t is long");
#endif

// ---- which pointer types each spelling takes ----------------------------------

template <class P>
concept prefixed_gesv = requires(P ipiv, double* a) { blasius_LAPACKE_dgesv_64(101, 2, 1, a, 2, ipiv, a, 1); };
template <class P>
concept prefixed_getrs = requires(P ipiv, const double* a, double* b) { blasius_LAPACKE_dgetrs_64(101, 'N', 2, 1, a, 2, ipiv, b, 1); };

static_assert(prefixed_gesv<long*> && prefixed_gesv<long long*> && prefixed_gesv<blasius_int64*>);
static_assert(!prefixed_gesv<int*> && !prefixed_gesv<unsigned long*> && !prefixed_gesv<const long*> && !prefixed_gesv<const long long*>);
static_assert(prefixed_getrs<const long*> && prefixed_getrs<const long long*> && prefixed_getrs<long*> && prefixed_getrs<long long*>);
static_assert(!prefixed_getrs<const int*> && !prefixed_getrs<const unsigned long long*>);

#if !defined(BLASIUS_PREFIXED)
template <class P>
concept suffixed_gesv = requires(P ipiv, double* a) { LAPACKE_dgesv_64(101, 2, 1, a, 2, ipiv, a, 1); };
static_assert(suffixed_gesv<long*> && suffixed_gesv<long long*>);
static_assert(!suffixed_gesv<int*> && !suffixed_gesv<unsigned long*>);
#endif

#if !defined(BLASIUS_PREFIXED) && defined(BLASIUS_ILP64)
template <class P>
concept unsuffixed_gesv = requires(P ipiv, double* a) { LAPACKE_dgesv(101, 2, 1, a, 2, ipiv, a, 1); };
static_assert(unsuffixed_gesv<long*> && unsuffixed_gesv<long long*>);
static_assert(!unsuffixed_gesv<int*>);
#elif !defined(BLASIUS_PREFIXED)
// LP64 unsuffixed names take int: no overloads there.
template <class P>
concept unsuffixed_gesv = requires(P ipiv, double* a) { LAPACKE_dgesv(101, 2, 1, a, 2, ipiv, a, 1); };
static_assert(unsuffixed_gesv<int*> && !unsuffixed_gesv<long*> && !unsuffixed_gesv<long long*>);
#endif

// ---- run time -------------------------------------------------------------------

namespace {

bool near(double a, double b) { return std::fabs(a - b) < 1e-12; }

int failures = 0;

/*  [ 4 3 ] x = [ 10 ]   x = (1, 2); partial pivoting swaps the rows, so
 *  [ 6 3 ]     [ 12 ]   ipiv = (2, 2) (1-based). */
template <class I, class Solve>
void check_gesv(const char* what, Solve solve) {
    double a[4] = {4, 3, 6, 3};
    double b[2] = {10, 12};
    I ipiv[2] = {0, 0};
    const auto info = solve(a, b, ipiv);
    const bool ok = info == 0 && near(b[0], 1) && near(b[1], 2) && ipiv[0] == 2 && ipiv[1] == 2;
    std::printf("  %-48s info=%lld x=(%g, %g) ipiv=(%lld, %lld) %s\n", what, static_cast<long long>(info), b[0], b[1],
                static_cast<long long>(ipiv[0]), static_cast<long long>(ipiv[1]), ok ? "ok" : "FAILED");
    failures += ok ? 0 : 1;
}

// getrf then getrs: the pivots go back in through a const pointer.
template <class I, class Factor, class Solve>
void check_getrs(const char* what, Factor factor, Solve solve) {
    double a[4] = {4, 3, 6, 3};
    double b[2] = {10, 12};
    I ipiv[2] = {0, 0};
    const auto f = factor(a, ipiv);
    const I* cpiv = ipiv;
    const auto s = solve(a, cpiv, b);
    const bool ok = f == 0 && s == 0 && near(b[0], 1) && near(b[1], 2);
    std::printf("  %-48s x=(%g, %g) %s\n", what, b[0], b[1], ok ? "ok" : "FAILED");
    failures += ok ? 0 : 1;
}

} // namespace

int main() {
    std::printf("%s: blasius_int64 is %s\n", TEST_CONFIG, std::is_same_v<blasius_int64, long> ? "long" : "long long");

    check_gesv<long>("blasius_LAPACKE_dgesv_64, long*",
                     [](double* a, double* b, long* p) { return blasius_LAPACKE_dgesv_64(101, 2, 1, a, 2, p, b, 1); });
    check_gesv<long long>("blasius_LAPACKE_dgesv_64, long long*",
                          [](double* a, double* b, long long* p) { return blasius_LAPACKE_dgesv_64(101, 2, 1, a, 2, p, b, 1); });
    check_getrs<long long>(
        "blasius_LAPACKE_dgetrf/getrs_64, long long*",
        [](double* a, long long* p) { return blasius_LAPACKE_dgetrf_64(101, 2, 2, a, 2, p); },
        [](const double* a, const long long* p, double* b) { return blasius_LAPACKE_dgetrs_64(101, 'N', 2, 1, a, 2, p, b, 1); });
    check_getrs<long>(
        "blasius_LAPACKE_dgetrf/getrs_64, long*", [](double* a, long* p) { return blasius_LAPACKE_dgetrf_64(101, 2, 2, a, 2, p); },
        [](const double* a, const long* p, double* b) { return blasius_LAPACKE_dgetrs_64(101, 'N', 2, 1, a, 2, p, b, 1); });

#if !defined(BLASIUS_PREFIXED)
    check_gesv<long>("LAPACKE_dgesv_64, long*", [](double* a, double* b, long* p) { return LAPACKE_dgesv_64(101, 2, 1, a, 2, p, b, 1); });
    check_gesv<long long>("LAPACKE_dgesv_64, long long*",
                          [](double* a, double* b, long long* p) { return LAPACKE_dgesv_64(101, 2, 1, a, 2, p, b, 1); });
#endif
#if !defined(BLASIUS_PREFIXED) && defined(BLASIUS_ILP64)
    check_gesv<long>("LAPACKE_dgesv (BLASIUS_ILP64), long*",
                     [](double* a, double* b, long* p) { return LAPACKE_dgesv(101, 2, 1, a, 2, p, b, 1); });
    check_gesv<long long>("LAPACKE_dgesv (BLASIUS_ILP64), long long*",
                          [](double* a, double* b, long long* p) { return LAPACKE_dgesv(101, 2, 1, a, 2, p, b, 1); });
#endif

    std::printf("%s\n", failures == 0 ? "all checks passed" : "FAILED");
    return failures == 0 ? 0 : 1;
}
