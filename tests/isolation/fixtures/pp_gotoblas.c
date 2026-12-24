/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pp_gotoblas.c
 * @brief OpenBLAS-shaped constructor window: the constructor calls gotoblas_init by name, so a
 *        global copy's gotoblas_init runs instead (bound inside dlopen, before any rebinding) and
 *        this copy stays uninitialised.
 *
 * Its own guarded gotoblas_init, called after rebinding, repairs it.
 */
#include "pp_common.h"

static int initialised; /* this copy's state; never interposed */

FX_API void gotoblas_init(void) {
    if (initialised) { return; }
    initialised = FX_TAG;
}

__attribute__((constructor)) static void pp_ctor(void) { gotoblas_init(); }

FX_API double cblas_ddot(FX_INT n, const double* x, FX_INT incx, const double* y, FX_INT incy) {
    (void)x;
    (void)incx;
    (void)y;
    (void)incy;
    return initialised == FX_TAG ? FX_TAG * 1000.0 + (double)n : -1.0;
}
