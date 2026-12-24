/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file program.c
 * @brief A program that knows nothing of BLASius: it is linked with -lblas, here the toy one, and
 *        prints the ddot it gets.
 *
 * Built with NEEDS_EXTRA it also calls a name that only the toy library has.
 */
#include <stdio.h>

double ddot_(const int* n, const double* x, const int* incx, const double* y, const int* incy);
int own_extra_(void);

int main(void) {
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    const int n = 3;
    const int one = 1;
    printf("ddot %g\n", ddot_(&n, x, &one, y, &one));
    (void)fflush(stdout);
#ifdef NEEDS_EXTRA
    printf("extra %d\n", own_extra_());
#endif
    return 0;
}
