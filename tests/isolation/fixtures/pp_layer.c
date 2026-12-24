/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pp_layer.c
 * @brief The lazy provider's layer, linked -z lazy.
 *
 * fxl_dnrm2 calls cblas_ddot by name: unrebound, that resolves to the LP64 stub
 * in global scope.
 */
#include "pp_common.h"

extern double cblas_ddot(long long n, const double* x, long long incx, const double* y, long long incy);

FX_API double fxl_ddot(long long n) { return 1000.0 + (double)n; }

FX_API double fxl_dnrm2(long long n) {
    const double x = 0.0;
    return cblas_ddot(n, &x, 1, &x, 1);
}
