/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file prefixed.c
 * @brief A meson Consumer that builds BLASius from source when no installed copy is found
 *        (tests/consumers/meson/subproject): one prefixed routine, blasius_cblas_dgemm, through
 *        dispatch to the Shipped baseline. Built from `dependency('blasius', fallback: ...)`.
 */
#define BLASIUS_PREFIXED /* only the blasius_* spellings: this file names them itself */
#include <stdio.h>

#include <blasius/blasius.h>

int main(void) {
    /* Row-major 2x2: C = A * B. */
    const double a[4] = {1.0, 2.0, 3.0, 4.0};
    const double b[4] = {5.0, 6.0, 7.0, 8.0};
    double c[4] = {0.0, 0.0, 0.0, 0.0};
    const double want[4] = {19.0, 22.0, 43.0, 50.0};
    blasius_cblas_dgemm(101 /* RowMajor */, 111 /* NoTrans */, 111, 2, 2, 2, 1.0, a, 2, b, 2, 0.0, c, 2);
    for (int i = 0; i < 4; ++i) {
        if (c[i] != want[i]) {
            printf("meson subproject prefixed: c[%d] = %.1f, expected %.1f\n", i, c[i], want[i]);
            return 1;
        }
    }
    printf("meson subproject prefixed: dgemm ok\n");
    return 0;
}
