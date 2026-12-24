/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pp_omplazy.c
 * @brief MKL-shaped provider on an OpenMP runtime it does not link: on its first call it maps the
 *        runtime (RTLD_GLOBAL, as libmkl_rt does libiomp5) and its threading layer, which carries
 *        the undefined `__kmpc_fork_call`.
 *
 * The first call is the prime hook's length-1 call: it maps and starts nothing. Only a longer call
 * runs a parallel region, which starts the runtime.
 *
 *   PP_RT_PATH     the runtime object to promote to global scope
 *   PP_LAYER_PATH  the threading layer (pp_omplayer.c)
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

#include "pp_common.h"

typedef void (*layer_fn)(void);
static layer_fn l_fork;

static void load_layer(void) {
    if (l_fork) { return; }
    if (!dlopen(PP_RT_PATH, RTLD_NOW | RTLD_GLOBAL)) {
        (void)fprintf(stderr, "pp_omplazy: %s\n", dlerror());
        abort();
    }
    void* h = dlopen(PP_LAYER_PATH, RTLD_LAZY | RTLD_GLOBAL);
    if (!h) {
        (void)fprintf(stderr, "pp_omplazy: %s\n", dlerror());
        abort();
    }
    l_fork = (layer_fn)dlsym(h, "fxl_fork");
}

FX_API double cblas_ddot(FX_INT n, const double* x, FX_INT incx, const double* y, FX_INT incy) {
    (void)x;
    (void)incx;
    (void)y;
    (void)incy;
    load_layer();
    if (n > 1) { l_fork(); }
    return FX_TAG * 1000.0 + (double)n;
}
