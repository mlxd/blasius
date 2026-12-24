// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_plain_provider.c
 * @brief Test-fixture provider with plain CBLAS names, plus MKL's `_64` ILP64 names.
 *
 * The one-word tests (test_one_word.cpp) copy it into a fake filesystem as
 * libmkl_rt.so.3 or as AOCL's libflame.so, so the library discovery picks
 * for a provider word is really loaded and dispatched to. cblas_ddot returns
 * FX_SCALE times the dot product, so a call shows it came from here.
 */
// NOLINTBEGIN(misc-use-internal-linkage): a fixture shared library: these functions are its exported ABI
typedef long long i64;

#define FX_SCALE 10.0

static double ddot_impl(i64 n, const double* x, i64 incx, const double* y, i64 incy) {
    double acc = 0.0;
    for (i64 i = 0; i < n; ++i) {
        acc += x[i * incx] * y[i * incy];
    }
    return FX_SCALE * acc;
}

double cblas_ddot(const int n, const double* x, const int incx, const double* y, const int incy) { return ddot_impl(n, x, incx, y, incy); }

double cblas_ddot_64(const i64 n, const double* x, const i64 incx, const double* y, const i64 incy) {
    return ddot_impl(n, x, incx, y, incy);
}
// NOLINTEND(misc-use-internal-linkage)
