/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file provider.c
 * @brief A dense provider that signs its answers, for the coexistence tests.
 *
 * Its dgemm writes TAG to C[0] instead of a product, so the result of a call says
 * which library served it. Its `cblas_dgemm` calls its own `dgemm_` by name, as
 * real providers do. That inner call is what another library with the same names
 * in global scope can take: the answer is then not TAG.
 *
 * CMakeLists.txt builds it once per provider: TAG is its signature, BLAS_INT its
 * index type, and for `64_` names the functions are renamed on the command line.
 * The last three routines are the ones libblastrampoline calls to recognise a
 * library it is told to forward to, so the file serves both sides.
 */
#include <complex.h>
#include <math.h>

/** @brief Reference BLAS dgemm by name; writes TAG to C[0]. */
void dgemm_(const char* transa, const char* transb, const BLAS_INT* m, const BLAS_INT* n, const BLAS_INT* k, const double* alpha,
            const double* a, const BLAS_INT* lda, const double* b, const BLAS_INT* ldb, const double* beta, double* c, const BLAS_INT* ldc);
void dgemm_(const char* transa, const char* transb, const BLAS_INT* m, const BLAS_INT* n, const BLAS_INT* k, const double* alpha,
            const double* a, const BLAS_INT* lda, const double* b, const BLAS_INT* ldb, const double* beta, double* c,
            const BLAS_INT* ldc) {
    (void)transa, (void)transb, (void)m, (void)n, (void)k, (void)alpha, (void)a, (void)lda, (void)b, (void)ldb, (void)beta, (void)ldc;
    c[0] = TAG;
}

/** @brief CBLAS dgemm; calls this library's own dgemm_ through the loader. */
void cblas_dgemm(int layout, int transa, int transb, BLAS_INT m, BLAS_INT n, BLAS_INT k, double alpha, const double* a, BLAS_INT lda,
                 const double* b, BLAS_INT ldb, double beta, double* c, BLAS_INT ldc);
void cblas_dgemm(int layout, int transa, int transb, BLAS_INT m, BLAS_INT n, BLAS_INT k, double alpha, const double* a, BLAS_INT lda,
                 const double* b, BLAS_INT ldb, double beta, double* c, BLAS_INT ldc) {
    (void)layout, (void)transa, (void)transb;
    dgemm_("N", "N", &m, &n, &k, &alpha, a, &lda, b, &ldb, &beta, c, &ldc);
}

/** @brief CBLAS ddot, which BLASius looks for before it takes a library as a provider. */
double cblas_ddot(BLAS_INT n, const double* x, BLAS_INT incx, const double* y, BLAS_INT incy);
double cblas_ddot(BLAS_INT n, const double* x, BLAS_INT incx, const double* y, BLAS_INT incy) {
    double s = 0;
    for (BLAS_INT i = 0; i < n; ++i) {
        s += x[i * incx] * y[i * incy];
    }
    return s;
}

/** @brief Reference BLAS isamax. */
BLAS_INT isamax_(const BLAS_INT* n, const float* x, const BLAS_INT* incx);
BLAS_INT isamax_(const BLAS_INT* n, const float* x, const BLAS_INT* incx) {
    BLAS_INT best = 0;
    for (BLAS_INT i = 0; i < *n; ++i) {
        if (best == 0 || fabsf(x[i * *incx]) > fabsf(x[(best - 1) * *incx])) { best = i + 1; }
    }
    return best;
}

/** @brief Reference BLAS sdot. */
float sdot_(const BLAS_INT* n, const float* x, const BLAS_INT* incx, const float* y, const BLAS_INT* incy);
float sdot_(const BLAS_INT* n, const float* x, const BLAS_INT* incx, const float* y, const BLAS_INT* incy) {
    float s = 0;
    for (BLAS_INT i = 0; i < *n; ++i) {
        s += x[i * *incx] * y[i * *incy];
    }
    return s;
}

/** @brief Reference BLAS zdotc. */
double _Complex zdotc_(const BLAS_INT* n, const double _Complex* x, const BLAS_INT* incx, const double _Complex* y, const BLAS_INT* incy);
double _Complex zdotc_(const BLAS_INT* n, const double _Complex* x, const BLAS_INT* incx, const double _Complex* y, const BLAS_INT* incy) {
    double _Complex s = 0;
    for (BLAS_INT i = 0; i < *n; ++i) {
        s += conj(x[i * *incx]) * y[i * *incy];
    }
    return s;
}
