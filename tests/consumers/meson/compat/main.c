/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file main.c
 * @brief A meson Consumer that calls a standard name, cblas_ddot, declared here the way a stock
 *        cblas.h declares it, and links one of the standard-name libraries (tests/consumers/meson):
 *        blasius-compat or blasius-override (LP64), or blasius-compat64 when built with
 *        -DCOMPAT_ILP64, where the unsuffixed name takes 64-bit integers.
 */
#include <stdint.h>
#include <stdio.h>

#ifdef COMPAT_ILP64
typedef int64_t blas_index;
#else
typedef int blas_index;
#endif

/** @brief The standard CBLAS prototype; BLASius's compat or override library defines it. */
double cblas_ddot(blas_index n, const double* x, blas_index incx, const double* y, blas_index incy);

int main(void) {
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    const double got = cblas_ddot(3, x, 1, y, 1);
    if (got != 32.0) {
        printf("meson compat: ddot = %.1f, expected 32.0\n", got);
        return 1;
    }
    printf("meson compat: ddot ok\n");
    return 0;
}
