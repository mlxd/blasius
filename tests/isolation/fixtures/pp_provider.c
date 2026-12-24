/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pp_provider.c
 * @brief A plain-named provider.
 *
 * cblas_ddot reaches fx_kernel by name and cblas_dnrm2 reaches cblas_ddot by
 * name: the internal references that a stub or another provider copy in global
 * scope captures.
 */
#include "pp_common.h"

FX_API double fx_kernel(FX_INT n) { return FX_TAG * 1000.0 + (double)n; }

FX_API double cblas_ddot(FX_INT n, const double* x, FX_INT incx, const double* y, FX_INT incy) {
    (void)x;
    (void)incx;
    (void)y;
    (void)incy;
    return fx_kernel(n);
}

FX_API double cblas_dnrm2(FX_INT n, const double* x, FX_INT incx) { return cblas_ddot(n, x, incx, x, incx); }
