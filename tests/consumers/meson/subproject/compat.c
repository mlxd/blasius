/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file compat.c
 * @brief A meson Consumer that calls a standard name, cblas_ddot, declared here the way a stock
 *        cblas.h declares it, and links blasius-compat (tests/consumers/meson/subproject), from
 *        the installed copy or from BLASius built from source as a subproject.
 */
#include <stdio.h>

/** @brief The standard CBLAS prototype; BLASius's compat library defines it. */
double cblas_ddot(int n, const double* x, int incx, const double* y, int incy);

int main(void) {
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    const double got = cblas_ddot(3, x, 1, y, 1);
    if (got != 32.0) {
        printf("meson subproject compat: ddot = %.1f, expected 32.0\n", got);
        return 1;
    }
    printf("meson subproject compat: ddot ok\n");
    return 0;
}
