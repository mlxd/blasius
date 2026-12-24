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
 *   cblas_zdotc_sub    stores (FX_TAG, n)
 *   dgemmt             stores FX_TAG in its first argument
 *   dgemmtr            stores -FX_TAG: the wrong routine, when dgemmt is there
 *   zher2k             not a rank-2k update: takes 35 addresses and 6 hidden lengths, and stores
 *                      in the first what it saw of the rest
 *   dladiv, sladiv     store (FX_TAG + the first argument, the sum of the other three)
 *   zladiv, cladiv     abort: a COMPLEX function, which no caller can use without knowing how this
 *                      provider returns one
 *   chla_transtype     a CHARACTER function: '0' + FX_TAG when its argument and the length of its
 *                      result arrive, else '?'
 *   dlamch             FX_TAG times the character's code, or -1 when its length does not arrive
 *   dgees              not a Schur factorisation: calls its procedure argument with (FX_TAG, 2) and
 *                      stores the LOGICAL result in its third argument
 *   dgetrf             FX_TAG=2 only, a LAPACK Gap: stores 7 in INFO, its last argument
 *   sgemmtr            FX_TAG=1 only, with no sgemmt beside it
 *   dasum              FX_TAG=2 only: a Gap
 *   dscal              FX_TAG=2 only: stores the provider's thread count, to show the requested one
 *                      arrived before the call
 * Nothing exports dnrm2, xerbla, dlasq2, dgetrs or zgedmdq.
 */
/* NOLINTBEGIN(misc-use-internal-linkage,bugprone-macro-parentheses,readability-non-const-parameter): a fixture shared library: these functions are its exported ABI; INT is a type; signatures match the reference prototypes */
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
#define PTRS5(a)   double *a##_v, double *a##_w, double *a##_x, double *a##_y, double *a##_z
#define SUM5(a, k) ((*a##_v * (k)) + (*a##_w * ((k) + 1)) + (*a##_x * ((k) + 2)) + (*a##_y * ((k) + 3)) + (*a##_z * ((k) + 4)))

static atomic_int fx_threads = 1;

#define FX_ROUTINES(INT, F, C)                                                                                                           \
    double C(cblas_ddot)(INT n, const double* x, INT incx, const double* y, INT incy) {                                                  \
        double sum = 0.0;                                                                                                                \
        for (INT i = 0; i < n; ++i)                                                                                                      \
            sum += x[(ptrdiff_t)i * incx] * y[(ptrdiff_t)i * incy];                                                                      \
        return FX_TAG * sum;                                                                                                             \
    }                                                                                                                                    \
    void C(cblas_zdotc_sub)(INT n, const void* x, INT incx, const void* y, INT incy, void* result) {                                     \
        (void)x, (void)incx, (void)y, (void)incy;                                                                                        \
        ((double*)result)[0] = FX_TAG;                                                                                                   \
        ((double*)result)[1] = (double)n;                                                                                                \
    }                                                                                                                                    \
    double F(ddot)(const INT* n, const double* x, const INT* incx, const double* y, const INT* incy) {                                   \
        return C(cblas_ddot)(*n, x, *incx, y, *incy);                                                                                    \
    }                                                                                                                                    \
    float F(sdot)(const INT* n, const float* x, const INT* incx, const float* y, const INT* incy) {                                      \
        (void)incx, (void)incy;                                                                                                          \
        return (float)FX_TAG * (float)*n * x[0] * y[0];                                                                                  \
    }                                                                                                                                    \
    void F(dgemmt)(double* result) { *result = FX_TAG; }                                                                                 \
    void F(dgemmtr)(double* result) { *result = -FX_TAG; }                                                                               \
    void F(zher2k)(PTRS5(a), PTRS5(b), PTRS5(c), PTRS5(d), PTRS5(e), PTRS5(f), PTRS5(g), size_t l0, size_t l1, size_t l2, size_t l3,     \
                   size_t l4, size_t l5) {                                                                                               \
        const double lengths = (double)((l0 * 1) + (l1 * 2) + (l2 * 3) + (l3 * 4) + (l4 * 5) + (l5 * 6));                                \
        *a_v = (FX_TAG * 1e6) + SUM5(a, 1) + SUM5(b, 6) + SUM5(c, 11) + SUM5(d, 16) + SUM5(e, 21) + SUM5(f, 26) + SUM5(g, 31) + lengths; \
    }                                                                                                                                    \
    void F(dladiv)(const double* a, const double* b, const double* c, const double* d, double* p, double* q) {                           \
        *p = FX_TAG + *a;                                                                                                                \
        *q = *b + *c + *d;                                                                                                               \
    }                                                                                                                                    \
    void F(sladiv)(const float* a, const float* b, const float* c, const float* d, float* p, float* q) {                                 \
        *p = FX_TAG + *a;                                                                                                                \
        *q = *b + *c + *d;                                                                                                               \
    }                                                                                                                                    \
    void F(zladiv)(void) { abort(); }                                                                                                    \
    void F(cladiv)(void) { abort(); }                                                                                                    \
    void F(chla_transtype)(char* result, size_t length, const INT* trans) {                                                              \
        *result = (length == 1 && *trans == 111) ? (char)('0' + FX_TAG) : '?';                                                           \
    }                                                                                                                                    \
    double F(dlamch)(const char* what, size_t length) { return length == 1 ? (double)FX_TAG * *what : -1.0; }                            \
    void F(dgees)(const char* jobvs, INT (*select)(const double*, const double*), INT* selected) {                                       \
        const double re = FX_TAG;                                                                                                        \
        const double im = 2.0;                                                                                                           \
        (void)jobvs;                                                                                                                     \
        *selected = select(&re, &im);                                                                                                    \
    }                                                                                                                                    \
    void C(openblas_set_num_threads)(int n) { atomic_store(&fx_threads, n); }                                                            \
    int C(openblas_get_num_threads)(void) { return atomic_load(&fx_threads); }

FX_ROUTINES(int32_t, F32, C32)
FX_ROUTINES(int64_t, F64, C64)

#if FX_TAG == 1
void fxn_sgemmtr_(double* result) { *result = -FX_TAG; }
void fxn_sgemmtr_64_(double* result) { *result = -FX_TAG; }
#else
double fxn_dasum_(const int32_t* n, const double* x, const int32_t* incx) { return (void)x, (void)incx, 100.0 * *n; }
double fxn_dasum_64_(const int64_t* n, const double* x, const int64_t* incx) { return (void)x, (void)incx, 100.0 * (double)*n; }
void fxn_dscal_(const int32_t* n, const double* alpha, double* x, const int32_t* incx) {
    (void)n, (void)alpha, (void)incx;
    x[0] = atomic_load(&fx_threads);
}
void fxn_dscal_64_(const int64_t* n, const double* alpha, double* x, const int64_t* incx) {
    (void)n, (void)alpha, (void)incx;
    x[0] = atomic_load(&fx_threads);
}
void fxn_dgetrf_(const int32_t* m, const int32_t* n, double* a, const int32_t* lda, int32_t* ipiv, int32_t* info) {
    (void)m, (void)n, (void)a, (void)lda, (void)ipiv;
    *info = 7;
}
void fxn_dgetrf_64_(const int64_t* m, const int64_t* n, double* a, const int64_t* lda, int64_t* ipiv, int64_t* info) {
    (void)m, (void)n, (void)a, (void)lda, (void)ipiv;
    *info = 7;
}
#endif
/* NOLINTEND(misc-use-internal-linkage,bugprone-macro-parentheses,readability-non-const-parameter) */
