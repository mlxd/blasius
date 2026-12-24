/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file fortran_main.c
 * @brief Calls ddot_ the way a Fortran compiler does, with 32-bit integers, or with 64-bit ones
 *        under FORTRAN_ILP64 (-fdefault-integer-8); DDOT names the symbol, ddot_ or ddot_64_.
 *        Links BLASius::fortran or BLASius::fortran64.
 */
#include <stdio.h>

#ifdef FORTRAN_ILP64
typedef long long fortran_int;
#else
typedef int fortran_int;
#endif

double DDOT(const fortran_int* n, const double* x, const fortran_int* incx, const double* y, const fortran_int* incy);

int main(void) {
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    const fortran_int n = 3;
    const fortran_int one = 1;
    printf("ddot=%g\n", DDOT(&n, x, &one, y, &one));
    return 0;
}
