/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pp_same.c
 * @brief One provider in two widths under the same names (AOCL, plain OpenBLAS, ArmPL).
 *
 * The constructor calls fxs_setup by name: with the other width's copy in
 * global scope, that copy's fxs_setup runs and this one stays unset. No hook
 * repairs it, which is why Swap prepare refuses the pair.
 */
#include "pp_common.h"

static int state;

FX_API void fxs_setup(void) { state = FX_TAG; }

__attribute__((constructor)) static void pp_ctor(void) { fxs_setup(); }

FX_API double cblas_ddot(FX_INT n, const double* x, FX_INT incx, const double* y, FX_INT incy) {
    (void)x;
    (void)incx;
    (void)y;
    (void)incy;
    return state == FX_TAG ? FX_TAG * 1000.0 + (double)n : -1.0;
}
