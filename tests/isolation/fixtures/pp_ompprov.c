/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pp_ompprov.c
 * @brief A provider threaded by an OpenMP runtime (pp_omprt.c) it links.
 *
 * Its parallel region is a call to PP_FORK by name, bound the way a real provider's is: global
 * scope first, so a runtime another provider promoted to global scope captures it (AOCL after MKL
 * INTEL), else the copy it links. A length-1 call does no parallel work, as MKL's prime call does
 * not, so it never starts the runtime.
 *
 *   PP_FORK  __kmpc_fork_call (LLVM family) or GOMP_parallel
 */
#include "pp_common.h"

extern void PP_FORK(void);

#ifdef PP_MKL_API
/* The control API an MKL preset looks for, so the provider's serving runtime is recorded. */
FX_API void MKL_Set_Num_Threads(int n) { (void)n; }
FX_API int MKL_Get_Max_Threads(void) { return 1; }
#endif

FX_API double cblas_ddot(FX_INT n, const double* x, FX_INT incx, const double* y, FX_INT incy) {
    (void)x;
    (void)incx;
    (void)y;
    (void)incy;
    if (n > 1) { PP_FORK(); }
    return FX_TAG * 1000.0 + (double)n;
}
