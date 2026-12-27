/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_fortran_names_provider.c
 * @brief Fixture provider for the Fortran entry points, built twice: FX_TAG=1 (active) and
 *        FX_TAG=2 (the other side of a Swap, and the Baseline provider of the Gap tests).
 *
 * Symbol mangling: prefix `fxn_`, ILP64 suffix `64_`, so `fxn_cblas_ddot`, `fxn_cblas_ddot64_`,
 * `fxn_ddot_` and `fxn_ddot_64_`.
 *   cblas_ddot, ddot   FX_TAG times the dot product
 *   sdot               the same, a REAL function
 *   cblas_?dotc_sub    not a dot product: stores (FX_TAG * n, incx * Re x + incy * Im y)
 *   cblas_?dotu_sub    the same with -FX_TAG
 *   dgemmt             stores FX_TAG in C
 *   dgemmtr            stores -FX_TAG in C: the wrong routine, when dgemmt is there
 *   cgedmdq            not a decomposition: of the routines with the most arguments, 35 addresses and
 *                      6 hidden lengths. Takes each address for a double's, and stores in the first
 *                      what it saw of the rest
 *   dladiv, sladiv     store (FX_TAG + the first argument, the sum of the other three)
 *   zladiv, cladiv     abort: a COMPLEX function, which no caller can use without knowing how this
 *                      provider returns one
 *   chla_transtype     a CHARACTER function: '0' + FX_TAG when its argument and the length of its
 *                      result arrive, else '?'
 *   dlamch             FX_TAG times the character's code, or -1 when its length does not arrive
 *   ilaenv             FX_TAG * 10000 + 100 times the length of NAME + the length of OPTS, or -1
 *                      when an address or an integer does not arrive
 *   dgees              not a Schur factorisation: calls its procedure argument with (FX_TAG, 2) and
 *                      stores the LOGICAL result in SDIM
 *   dgetrf             FX_TAG=2 only, a LAPACK Gap: stores 7 in INFO, its last argument
 *   sgemmtr            FX_TAG=1 only, with no sgemmt beside it
 *   dasum              FX_TAG=2 only: a Gap
 *   dscal              FX_TAG=2 only: stores the provider's thread count, to show the requested one
 *                      arrived before the call
 * Nothing exports dnrm2, xerbla, dlasq2, dgetrs or zgedmdq.
 */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#ifndef FX_TAG
#error "FX_TAG must be defined (1 or 2)"
#endif

#define F32(name)  fxn_##name##_
#define F64(name)  fxn_##name##_64_
#define C32(name)  fxn_##name
#define C64(name)  fxn_##name##64_
#define PTRS4(a)   const double *a##_w, const double *a##_x, const double *a##_y, const double *a##_z
#define PTRS5(a)   const double *a##_v, PTRS4(a)
#define SUM5(a, k) ((*a##_v * (k)) + (*a##_w * ((k) + 1)) + (*a##_x * ((k) + 2)) + (*a##_y * ((k) + 3)) + (*a##_z * ((k) + 4)))

static atomic_int fx_threads = 1;

/* One COMPLEX dot product, whose parts have the type REAL. */
#define FX_DOT(INT, name, REAL, tag)                                                                  \
    extern void name(INT n, const void* x, INT incx, const void* y, INT incy, void* result) {         \
        ((REAL*)result)[0] = (REAL)(tag) * (REAL)n;                                                   \
        ((REAL*)result)[1] = ((REAL)incx * ((const REAL*)x)[0]) + ((REAL)incy * ((const REAL*)y)[1]); \
    }

#define FX_ROUTINES(INT, F, C)                                                                                                             \
    extern double C(cblas_ddot)(INT n, const double* x, INT incx, const double* y, INT incy) {                                             \
        double sum = 0.0;                                                                                                                  \
        for (INT i = 0; i < n; ++i)                                                                                                        \
            sum += x[(ptrdiff_t)i * incx] * y[(ptrdiff_t)i * incy];                                                                        \
        return FX_TAG * sum;                                                                                                               \
    }                                                                                                                                      \
    FX_DOT(INT, C(cblas_cdotc_sub), float, FX_TAG)                                                                                         \
    FX_DOT(INT, C(cblas_cdotu_sub), float, -FX_TAG)                                                                                        \
    FX_DOT(INT, C(cblas_zdotc_sub), double, FX_TAG)                                                                                        \
    FX_DOT(INT, C(cblas_zdotu_sub), double, -FX_TAG)                                                                                       \
    extern double F(ddot)(const INT* n, const double* x, const INT* incx, const double* y, const INT* incy) {                              \
        return C(cblas_ddot)(*n, x, *incx, y, *incy);                                                                                      \
    }                                                                                                                                      \
    extern float F(sdot)(const INT* n, const float* x, const INT* incx, const float* y, const INT* incy) {                                 \
        return (float)FX_TAG * (float)*n * x[0] * y[0];                                                                                    \
    }                                                                                                                                      \
    extern void F(dgemmt)(const char* uplo, const char* transa, const char* transb, const INT* n, const INT* k, const double* alpha,       \
                          const double* a, const INT* lda, const double* b, const INT* ldb, const double* beta, double* c,                 \
                          const INT* ldc) {                                                                                                \
        *c = FX_TAG;                                                                                                                       \
    }                                                                                                                                      \
    extern void F(dgemmtr)(const char* uplo, const char* transa, const char* transb, const INT* n, const INT* k, const double* alpha,      \
                           const double* a, const INT* lda, const double* b, const INT* ldb, const double* beta, double* c,                \
                           const INT* ldc) {                                                                                               \
        *c = -FX_TAG;                                                                                                                      \
    }                                                                                                                                      \
    extern void F(cgedmdq)(double* a_v, PTRS4(a), PTRS5(b), PTRS5(c), PTRS5(d), PTRS5(e), PTRS5(f), PTRS5(g), size_t l0, size_t l1,        \
                           size_t l2, size_t l3, size_t l4, size_t l5) {                                                                   \
        const double lengths = (double)((l0 * 1) + (l1 * 2) + (l2 * 3) + (l3 * 4) + (l4 * 5) + (l5 * 6));                                  \
        *a_v = (FX_TAG * 1e6) + SUM5(a, 1) + SUM5(b, 6) + SUM5(c, 11) + SUM5(d, 16) + SUM5(e, 21) + SUM5(f, 26) + SUM5(g, 31) + lengths;   \
    }                                                                                                                                      \
    extern void F(dladiv)(const double* a, const double* b, const double* c, const double* d, double* p, double* q) {                      \
        *p = FX_TAG + *a;                                                                                                                  \
        *q = *b + *c + *d;                                                                                                                 \
    }                                                                                                                                      \
    extern void F(sladiv)(const float* a, const float* b, const float* c, const float* d, float* p, float* q) {                            \
        *p = FX_TAG + *a;                                                                                                                  \
        *q = *b + *c + *d;                                                                                                                 \
    }                                                                                                                                      \
    extern void F(zladiv)(void) { abort(); }                                                                                               \
    extern void F(cladiv)(void) { abort(); }                                                                                               \
    extern void F(chla_transtype)(char* result, size_t length, const INT* trans) {                                                         \
        *result = (length == 1 && *trans == 111) ? (char)('0' + FX_TAG) : '?';                                                             \
    }                                                                                                                                      \
    extern double F(dlamch)(const char* what, size_t length) { return length == 1 ? (double)FX_TAG * *what : -1.0; }                       \
    extern INT F(ilaenv)(const INT* ispec, const char* name, const char* opts, const INT* n1, const INT* n2, const INT* n3, const INT* n4, \
                         size_t name_len, size_t opts_len) {                                                                               \
        const int arrived = *ispec == 1 && *name == 'D' && *opts == 'U' && *n1 == 11 && *n2 == 12 && *n3 == 13 && *n4 == 14;               \
        return arrived ? (INT)(((INT)FX_TAG * 10000) + (100 * (INT)name_len) + (INT)opts_len) : -1;                                        \
    }                                                                                                                                      \
    extern void F(dgees)(const char* jobvs, const char* sort, INT (*select)(const double*, const double*), const INT* n, double* a,        \
                         const INT* lda, INT sdim[1], double* wr, double* wi, double* vs, const INT* ldvs, double* work, const INT* lwork, \
                         INT bwork[1], INT info[1], size_t jobvs_len, size_t sort_len) {                                                   \
        const double re = FX_TAG;                                                                                                          \
        const double im = 2.0;                                                                                                             \
        *sdim = select(&re, &im);                                                                                                          \
        *info = (jobvs_len == 1 && sort_len == 1) ? 0 : -1;                                                                                \
    }                                                                                                                                      \
    extern void C(openblas_set_num_threads)(int n) { atomic_store(&fx_threads, n); }                                                       \
    extern int C(openblas_get_num_threads)(void) { return atomic_load(&fx_threads); }

FX_ROUTINES(int32_t, F32, C32)
FX_ROUTINES(int64_t, F64, C64)

#if FX_TAG == 1
extern void fxn_sgemmtr_(const char* uplo, const char* transa, const char* transb, const int32_t* n, const int32_t* k, const float* alpha,
                         const float* a, const int32_t* lda, const float* b, const int32_t* ldb, const float* beta, float* c,
                         const int32_t* ldc) {
    *c = -FX_TAG;
}
extern void fxn_sgemmtr_64_(const char* uplo, const char* transa, const char* transb, const int64_t* n, const int64_t* k,
                            const float* alpha, const float* a, const int64_t* lda, const float* b, const int64_t* ldb, const float* beta,
                            float* c, const int64_t* ldc) {
    *c = -FX_TAG;
}
#else
extern double fxn_dasum_(const int32_t* n, const double* x, const int32_t* incx) { return 100.0 * *n; }
extern double fxn_dasum_64_(const int64_t* n, const double* x, const int64_t* incx) { return 100.0 * (double)*n; }
extern void fxn_dscal_(const int32_t* n, const double* alpha, double* x, const int32_t* incx) { x[0] = atomic_load(&fx_threads); }
extern void fxn_dscal_64_(const int64_t* n, const double* alpha, double* x, const int64_t* incx) { x[0] = atomic_load(&fx_threads); }
extern void fxn_dgetrf_(const int32_t* m, const int32_t* n, double* a, const int32_t* lda, int32_t* ipiv, int32_t* info) { *info = 7; }
extern void fxn_dgetrf_64_(const int64_t* m, const int64_t* n, double* a, const int64_t* lda, int64_t* ipiv, int64_t* info) { *info = 7; }
#endif
