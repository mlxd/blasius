/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file ilp64_main.c
 *
 * -DMKL_ILP64 style: the unsuffixed name, 64-bit integers.
 */
#define BLASIUS_COMPAT
#define BLASIUS_ILP64
#include <stdio.h>

#include <blasius/blasius.h>

int main(void) {
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    /* `cblas_ddot` references the unprefixed symbol and takes 64-bit integers. */
    printf("ddot=%g\n", cblas_ddot(3, x, 1, y, 1));
    return 0;
}
