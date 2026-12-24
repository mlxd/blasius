/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file fake_mangled.c
 * @brief A preset-less static provider for the static link tests: prefix fk_,
 *        suffix 64_, ILP64.
 *
 * cblas_ddot returns 5000 plus the dot product, and the Fortran ddot 6000 plus it.
 */

/** @brief ddot under the fk_ / 64_ mangling, plus 5000. */
double fk_cblas_ddot64_(long long n, const double* x, long long incx, const double* y, long long incy) {
    double s = 0.0;
    for (long long i = 0; i < n; ++i) {
        s += x[i * incx] * y[i * incy];
    }
    return 5000.0 + s;
}

/** @brief The Fortran ddot under the same mangling: the cblas_ddot result plus 1000. */
double fk_ddot_64_(const long long* n, const double* x, const long long* incx, const double* y, const long long* incy) {
    return 1000.0 + fk_cblas_ddot64_(*n, x, *incx, y, *incy);
}
