/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pp_lazy.c
 * @brief MKL-shaped lazy provider: its layer is opened (RTLD_LAZY | RTLD_GLOBAL) on the first BLAS
 *        call, so a rebind before that call never sees the layer.
 *
 * ILP64 with plain names.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

#include "pp_common.h"

typedef double (*layer_fn)(long long);
static layer_fn l_ddot, l_dnrm2;

static void load_layer(void) {
    if (l_ddot) { return; }
    void* h = dlopen(PP_LAYER_PATH, RTLD_LAZY | RTLD_GLOBAL);
    if (!h) {
        fprintf(stderr, "pp_lazy: %s\n", dlerror());
        abort();
    }
    l_dnrm2 = (layer_fn)dlsym(h, "fxl_dnrm2");
    l_ddot = (layer_fn)dlsym(h, "fxl_ddot");
}

FX_API double cblas_ddot(long long n, const double* x, long long incx, const double* y, long long incy) {
    (void)x;
    (void)incx;
    (void)y;
    (void)incy;
    load_layer();
    return l_ddot(n);
}

FX_API double cblas_dnrm2(long long n, const double* x, long long incx) {
    (void)x;
    (void)incx;
    load_layer();
    return l_dnrm2(n);
}
