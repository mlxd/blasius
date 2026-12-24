/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file fortran.c
 * @brief As main.c, for the plain Fortran name ddot_: links blasius-fortran, or blasius-fortran64
 *        when built with -DCOMPAT_ILP64, where every integer is a 64-bit one.
 */
#include <stdint.h>
#include <stdio.h>

#ifdef COMPAT_ILP64
typedef int64_t fortran_int;
#else
typedef int32_t fortran_int;
#endif

/** @brief The call a Fortran compiler makes: every argument by address. */
double ddot_(const fortran_int* n, const double* x, const fortran_int* incx, const double* y, const fortran_int* incy);

int main(void) {
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    const fortran_int n = 3;
    const fortran_int one = 1;
    const double got = ddot_(&n, x, &one, y, &one);
    if (got != 32.0) {
        printf("meson fortran: ddot = %.1f, expected 32.0\n", got);
        return 1;
    }
    printf("meson fortran: ddot ok\n");
    return 0;
}
