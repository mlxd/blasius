/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_fortran_blas_provider.c
 * @brief CBLAS-routing fixture: the Fortran BLAS half of a provider that has no
 *        native CBLAS by default, added to the Fortran LAPACK of test_fortran_provider.c.
 *
 * Built into the `blas_*` variants of that fixture (src/mgr/CMakeLists.txt), under the same
 * `fxf_<name>_` / `fxf_<name>_64_` Fortran Symbol mangling and FX_TAG:
 *   FX_NATIVE_CBLAS   also export a native `cblas_ddot` (`fxf_cblas_ddot`, ILP64
 *                     `fxf_cblas_ddot64_`), so the provider mixes native and Adapter CBLAS
 *
 * Tagged results: Fortran ddot returns `sum(x * y) + 1000 * FX_TAG`, daxpy stores `10 * FX_TAG +
 * alpha * x[0]` in y[0], dscal stores `alpha * x[0] + 100 * FX_TAG` in x[0], and the native
 * cblas_ddot returns `-1000 * FX_TAG`. test_fortran_blas_all.c adds a weak no-op for every other
 * Fortran BLAS routine the CBLAS Adapter reaches, so every routine it builds is available here.
 */
/* NOLINTBEGIN(misc-use-internal-linkage,bugprone-macro-parentheses): a fixture shared library: these functions are its exported ABI; INT is a type, which cannot be parenthesised */
#include <stdint.h>

#include "test_asm_label.h"

#ifndef FX_TAG
#error "FX_TAG must be defined"
#endif

#define F32(name) "fxf_" #name "_"
#define F64(name) "fxf_" #name "_64_"

#define FX_BLAS_ROUTINES(W, INT, F)                                                                                                  \
    double fx_ddot##W(const INT* n, const double* x, const INT* incx, const double* y, const INT* incy) __asm__(ASM_LABEL(F(ddot))); \
    double fx_ddot##W(const INT* n, const double* x, const INT* incx, const double* y, const INT* incy) {                            \
        double sum = 0.0;                                                                                                            \
        for (INT i = 0; i < *n; ++i)                                                                                                 \
            sum += x[(int64_t)i * (int64_t)*incx] * y[(int64_t)i * (int64_t)*incy];                                                  \
        return sum + (1000.0 * FX_TAG);                                                                                              \
    }                                                                                                                                \
    void fx_daxpy##W(const INT* n, const double* alpha, const double* x, const INT* incx, double* y,                                 \
                     const INT* incy) __asm__(ASM_LABEL(F(daxpy)));                                                                  \
    void fx_daxpy##W(const INT* n, const double* alpha, const double* x, const INT* incx, double* y, const INT* incy) {              \
        (void)n, (void)incx, (void)incy;                                                                                             \
        y[0] = (10.0 * FX_TAG) + (*alpha * x[0]);                                                                                    \
    }                                                                                                                                \
    void fx_dscal##W(const INT* n, const double* alpha, double* x, const INT* incx) __asm__(ASM_LABEL(F(dscal)));                    \
    void fx_dscal##W(const INT* n, const double* alpha, double* x, const INT* incx) {                                                \
        (void)n, (void)incx;                                                                                                         \
        x[0] = (*alpha * x[0]) + (100.0 * FX_TAG);                                                                                   \
    }

FX_BLAS_ROUTINES(_32, int32_t, F32)
FX_BLAS_ROUTINES(_64, int64_t, F64)

#ifdef FX_NATIVE_CBLAS
/* Native cblas_ddot beside the Fortran BLAS. */
double fxf_cblas_ddot(int n, const double* x, int incx, const double* y, int incy) {
    (void)n, (void)x, (void)incx, (void)y, (void)incy;
    return -(1000.0 * FX_TAG);
}
double fxf_cblas_ddot64_(long long n, const double* x, long long incx, const double* y, long long incy) {
    (void)n, (void)x, (void)incx, (void)y, (void)incy;
    return -(1000.0 * FX_TAG);
}
#endif
/* NOLINTEND(misc-use-internal-linkage,bugprone-macro-parentheses) */
