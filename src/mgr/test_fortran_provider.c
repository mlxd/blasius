/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_fortran_provider.c
 * @brief LAPACKE-routing fixture: a provider with Fortran-style LAPACK and, by
 *        default, no LAPACKE and no CBLAS at all.
 *
 * Built several times:
 *   FX_TAG        tags each result, so a test can tell which provider ran
 *   FX_MANGLING   1: `fxf_dgesv_` / `fxf_dgesv_64_` (the Fortran rule derived
 *                    from C prefix `fxf_`, ILP64 suffix `64_`)
 *                 2: Accelerate's `dgesv$NEWLAPACK` / `dgesv$NEWLAPACK$ILP64`
 *   FX_F2C        return the REAL function slange's result as f2c does, as a
 *                 double (the Fortran return convention `f2c`, ADR 0012)
 *   FX_NATIVE     also export native LAPACKE_dgesv (returns 77) and the
 *                 provider's own LAPACKE_set_nancheck / LAPACKE_get_nancheck,
 *                 C prefix `fxf_`, ILP64 suffix `64_`
 *
 * test_fortran_provider_all.c adds a weak no-op for every other Fortran
 * routine the LAPACKE Adapter reaches, so every routine the Adapter builds is
 * available on this provider.
 *
 * Tagged results: dgesv stores 10 * FX_TAG in b[0]; dgetrf stores FX_TAG in
 * a[0]; dlange returns FX_TAG, slange FX_TAG + 0.5. dgesdd tags its workspace
 * query (100 + FX_TAG) and its compute checks that the workspace it is given
 * is the size its own query asked for: s[0] = FX_TAG when it is, -1 when the
 * query ran on another provider.
 */
/* NOLINTBEGIN(misc-use-internal-linkage,bugprone-macro-parentheses): a fixture shared library: these functions are its exported ABI; INT in FX_ROUTINES is a type, which cannot be parenthesised */
#include <stddef.h>
#include <stdint.h>

#include "test_asm_label.h"

#ifndef FX_TAG
#error "FX_TAG must be defined"
#endif

/* What the REAL function slange returns its result as. */
#ifdef FX_F2C
typedef double fx_real_result;
#else
typedef float fx_real_result;
#endif

/* Native LAPACKE index type, as the stubs spell it. The Fortran routines take
 * lapack.h's int32_t / int64_t instead, exactly as the Adapter's thunks call them. */
typedef long long i64;

#if FX_MANGLING == 2
#define F32(name) #name "$NEWLAPACK"
#define F64(name) #name "$NEWLAPACK$ILP64"
#else
#define F32(name) "fxf_" #name "_"
#define F64(name) "fxf_" #name "_64_"
#endif

/* One width's routines: INT is the index type, F the symbol spelling. */
#define FX_ROUTINES(W, INT, F)                                                                                                          \
    void fx_dgesv##W(const INT* n, const INT* nrhs, double* a, const INT* lda, INT* ipiv, double* b, const INT* ldb,                    \
                     INT* info) __asm__(ASM_LABEL(F(dgesv)));                                                                           \
    void fx_dgesv##W(const INT* n, const INT* nrhs, double* a, const INT* lda, INT* ipiv, double* b, const INT* ldb, INT* info) {       \
        (void)nrhs, (void)a, (void)lda, (void)ldb;                                                                                      \
        for (INT i = 0; i < *n; ++i)                                                                                                    \
            ipiv[i] = i + 1;                                                                                                            \
        b[0] = 10.0 * FX_TAG;                                                                                                           \
        *info = 0;                                                                                                                      \
    }                                                                                                                                   \
    void fx_dgetrf##W(const INT* m, const INT* n, double* a, const INT* lda, INT* ipiv, INT* info) __asm__(ASM_LABEL(F(dgetrf)));       \
    void fx_dgetrf##W(const INT* m, const INT* n, double* a, const INT* lda, INT* ipiv, INT* info) {                                    \
        (void)lda;                                                                                                                      \
        const INT k = *m < *n ? *m : *n;                                                                                                \
        for (INT i = 0; i < k; ++i)                                                                                                     \
            ipiv[i] = i + 1;                                                                                                            \
        a[0] = FX_TAG;                                                                                                                  \
        *info = 0;                                                                                                                      \
    }                                                                                                                                   \
    double fx_dlange##W(const char* norm, const INT* m, const INT* n, const double* a, const INT* lda, double* work,                    \
                        size_t norm_len) __asm__(ASM_LABEL(F(dlange)));                                                                 \
    double fx_dlange##W(const char* norm, const INT* m, const INT* n, const double* a, const INT* lda, double* work, size_t norm_len) { \
        (void)norm, (void)m, (void)n, (void)a, (void)lda, (void)work, (void)norm_len;                                                   \
        return FX_TAG;                                                                                                                  \
    }                                                                                                                                   \
    fx_real_result fx_slange##W(const char* norm, const INT* m, const INT* n, const float* a, const INT* lda, float* work,              \
                                size_t norm_len) __asm__(ASM_LABEL(F(slange)));                                                         \
    fx_real_result fx_slange##W(const char* norm, const INT* m, const INT* n, const float* a, const INT* lda, float* work,              \
                                size_t norm_len) {                                                                                      \
        (void)norm, (void)m, (void)n, (void)a, (void)lda, (void)work, (void)norm_len;                                                   \
        return FX_TAG + 0.5f;                                                                                                           \
    }                                                                                                                                   \
    void fx_dgesdd##W(const char* jobz, const INT* m, const INT* n, double* a, const INT* lda, double* s, double* u, const INT* ldu,    \
                      double* vt, const INT* ldvt, double* work, const INT* lwork, INT* iwork, INT* info,                               \
                      size_t jobz_len) __asm__(ASM_LABEL(F(dgesdd)));                                                                   \
    void fx_dgesdd##W(const char* jobz, const INT* m, const INT* n, double* a, const INT* lda, double* s, double* u, const INT* ldu,    \
                      double* vt, const INT* ldvt, double* work, const INT* lwork, INT* iwork, INT* info, size_t jobz_len) {            \
        (void)jobz, (void)m, (void)n, (void)a, (void)lda, (void)u, (void)ldu, (void)vt, (void)ldvt, (void)iwork;                        \
        (void)jobz_len;                                                                                                                 \
        *info = 0;                                                                                                                      \
        if (*lwork == -1) {                                                                                                             \
            /* Widen the window between query and compute for the Swap race. */                                                         \
            for (volatile int spin = 0; spin < 2000; ++spin) {}                                                                         \
            work[0] = 100 + FX_TAG;                                                                                                     \
            return;                                                                                                                     \
        }                                                                                                                               \
        s[0] = *lwork == 100 + FX_TAG ? FX_TAG : -1;                                                                                    \
    }

/* NOLINTBEGIN(readability-non-const-parameter): the LAPACK and LAPACKE signatures */
FX_ROUTINES(_32, int32_t, F32)
FX_ROUTINES(_64, int64_t, F64)

#ifdef FX_NATIVE
/* Native LAPACKE beside the Fortran LAPACK, and the provider's own NaN-check
 * flag (-1 until something sets it). */
static int fx_nancheck = -1;

int fxf_LAPACKE_dgesv(int layout, int n, int nrhs, double* a, int lda, int* ipiv, double* b, int ldb) {
    (void)layout, (void)n, (void)nrhs, (void)a, (void)lda, (void)ipiv, (void)b, (void)ldb;
    return 77;
}
i64 fxf_LAPACKE_dgesv64_(int layout, i64 n, i64 nrhs, double* a, i64 lda, i64* ipiv, double* b, i64 ldb) {
    (void)layout, (void)n, (void)nrhs, (void)a, (void)lda, (void)ipiv, (void)b, (void)ldb;
    return 77;
}
void fxf_LAPACKE_set_nancheck(int flag) { __atomic_store_n(&fx_nancheck, flag, __ATOMIC_RELAXED); }
int fxf_LAPACKE_get_nancheck(void) { return __atomic_load_n(&fx_nancheck, __ATOMIC_RELAXED); }
void fxf_LAPACKE_set_nancheck64_(int flag) { fxf_LAPACKE_set_nancheck(flag); }
int fxf_LAPACKE_get_nancheck64_(void) { return fxf_LAPACKE_get_nancheck(); }
#endif
/* NOLINTEND(readability-non-const-parameter) */
/* NOLINTEND(misc-use-internal-linkage,bugprone-macro-parentheses) */
