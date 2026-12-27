// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_provider.c
 * @brief Test-fixture provider library.
 *
 * Exposes a representative CBLAS subset under scipy-openblas-style mangled
 * names (scipy_ prefix; 64_ suffix for the ILP64 variants) so the dispatch
 * and correctness tests can exercise loading, mangling and resolution
 * without a real BLAS installed.
 *
 * Implementations are naive reference loops shared between widths via
 * widest-type helpers. Only the cases the tests use are covered: row-major,
 * no-transpose, positive increments.
 */
#include <math.h>
#include <stddef.h>

typedef long long i64;

/* ------------------------------------------------------------------ */
/* Width-agnostic implementations                                      */
/* ------------------------------------------------------------------ */

static float sdot_impl(i64 n, const float* x, i64 incx, const float* y, i64 incy) {
    float acc = 0.0F;
    for (i64 i = 0; i < n; ++i) {
        acc += x[i * incx] * y[i * incy];
    }
    return acc;
}

static double ddot_impl(i64 n, const double* x, i64 incx, const double* y, i64 incy) {
    double acc = 0.0;
    for (i64 i = 0; i < n; ++i) {
        acc += x[i * incx] * y[i * incy];
    }
    return acc;
}

static void daxpy_impl(i64 n, double alpha, const double* x, i64 incx, double* y, i64 incy) {
    for (i64 i = 0; i < n; ++i) {
        y[i * incy] += alpha * x[i * incx];
    }
}

static double dnrm2_impl(i64 n, const double* x, i64 incx) {
    double acc = 0.0;
    for (i64 i = 0; i < n; ++i) {
        acc += x[i * incx] * x[i * incx];
    }
    return sqrt(acc);
}

static double dasum_impl(i64 n, const double* x, i64 incx) {
    double acc = 0.0;
    for (i64 i = 0; i < n; ++i) {
        acc += fabs(x[i * incx]);
    }
    return acc;
}

static size_t idamax_impl(i64 n, const double* x, i64 incx) {
    size_t idx = 0;
    double best = -1.0;
    for (i64 i = 0; i < n; ++i) {
        const double v = fabs(x[i * incx]);
        if (v > best) {
            best = v;
            idx = (size_t)i;
        }
    }
    return idx;
}

static void zaxpy_impl(i64 n, const double* alpha, const double* x, i64 incx, double* y, i64 incy) {
    const double ar = alpha[0];
    const double ai = alpha[1];
    for (i64 i = 0; i < n; ++i) {
        const double xr = x[2 * i * incx];
        const double xi = x[(2 * i * incx) + 1];
        y[2 * i * incy] += (ar * xr) - (ai * xi);
        y[(2 * i * incy) + 1] += (ar * xi) + (ai * xr);
    }
}

static void dgemv_impl(i64 m, i64 n, double alpha, const double* a, i64 lda, const double* x, i64 incx, double beta, double* y, i64 incy) {
    for (i64 i = 0; i < m; ++i) {
        double acc = 0.0;
        for (i64 j = 0; j < n; ++j) {
            acc += a[(i * lda) + j] * x[j * incx];
        }
        y[i * incy] = (alpha * acc) + (beta * y[i * incy]);
    }
}

static void dger_impl(i64 m, i64 n, double alpha, const double* x, i64 incx, const double* y, i64 incy, double* a, i64 lda) {
    for (i64 i = 0; i < m; ++i) {
        for (i64 j = 0; j < n; ++j) {
            a[(i * lda) + j] += alpha * x[i * incx] * y[j * incy];
        }
    }
}

static void sgemm_impl(i64 m, i64 n, i64 k, float alpha, const float* a, i64 lda, const float* b, i64 ldb, float beta, float* c, i64 ldc) {
    for (i64 i = 0; i < m; ++i) {
        for (i64 j = 0; j < n; ++j) {
            float acc = 0.0F;
            for (i64 p = 0; p < k; ++p) {
                acc += a[(i * lda) + p] * b[(p * ldb) + j];
            }
            c[(i * ldc) + j] = (alpha * acc) + (beta * c[(i * ldc) + j]);
        }
    }
}

static void dgemm_impl(i64 m, i64 n, i64 k, double alpha, const double* a, i64 lda, const double* b, i64 ldb, double beta, double* c,
                       i64 ldc) {
    for (i64 i = 0; i < m; ++i) {
        for (i64 j = 0; j < n; ++j) {
            double acc = 0.0;
            for (i64 p = 0; p < k; ++p) {
                acc += a[(i * lda) + p] * b[(p * ldb) + j];
            }
            c[(i * ldc) + j] = (alpha * acc) + (beta * c[(i * ldc) + j]);
        }
    }
}

/* ------------------------------------------------------------------ */
/* LAPACKE subset: dgesv (row-major, partial-pivot Gauss, fixture-grade)*/
/* ------------------------------------------------------------------ */

static long long dgesv_impl(i64 n, i64 nrhs, double* a, i64 lda, i64* ipiv_out, double* b, i64 ldb) {
    for (i64 k = 0; k < n; ++k) {
        i64 piv = k;
        for (i64 i = k + 1; i < n; ++i) {
            if (fabs(a[(i * lda) + k]) > fabs(a[(piv * lda) + k])) { piv = i; }
        }
        if (a[(piv * lda) + k] == 0.0) { return k + 1; /* singular: LAPACK info convention */ }
        ipiv_out[k] = piv + 1; /* 1-based, LAPACK convention */
        if (piv != k) {
            for (i64 j = 0; j < n; ++j) {
                const double t = a[(k * lda) + j];
                a[(k * lda) + j] = a[(piv * lda) + j];
                a[(piv * lda) + j] = t;
            }
            for (i64 j = 0; j < nrhs; ++j) {
                const double t = b[(k * ldb) + j];
                b[(k * ldb) + j] = b[(piv * ldb) + j];
                b[(piv * ldb) + j] = t;
            }
        }
        for (i64 i = k + 1; i < n; ++i) {
            const double f = a[(i * lda) + k] / a[(k * lda) + k];
            a[(i * lda) + k] = f;
            for (i64 j = k + 1; j < n; ++j) {
                a[(i * lda) + j] -= f * a[(k * lda) + j];
            }
            for (i64 j = 0; j < nrhs; ++j) {
                b[(i * ldb) + j] -= f * b[(k * ldb) + j];
            }
        }
    }
    for (i64 k = n - 1; k >= 0; --k) {
        for (i64 j = 0; j < nrhs; ++j) {
            double s = b[(k * ldb) + j];
            for (i64 i = k + 1; i < n; ++i) {
                s -= a[(k * lda) + i] * b[(i * ldb) + j];
            }
            b[(k * ldb) + j] = s / a[(k * lda) + k];
        }
    }
    return 0;
}

extern int scipy_LAPACKE_dgesv(const int matrix_layout, const int n, const int nrhs, double* a, const int lda, int* ipiv, double* b,
                               const int ldb) {
    (void)matrix_layout; /* row-major only */
    i64 ipiv64[64] = {0};
    const long long info = dgesv_impl(n, nrhs, a, lda, ipiv64, b, ldb);
    for (int k = 0; k < n && k < 64; ++k) {
        ipiv[k] = (int)ipiv64[k];
    }
    return (int)info;
}

extern long long scipy_LAPACKE_dgesv64_(const int matrix_layout, const i64 n, const i64 nrhs, double* a, const i64 lda, i64* ipiv,
                                        double* b, const i64 ldb) {
    (void)matrix_layout;
    return dgesv_impl(n, nrhs, a, lda, ipiv, b, ldb);
}

/* Middle-level (_work) presence marker; the high-level fixture needs no
 * workspace, so this simply forwards. */
extern int scipy_LAPACKE_dgesv_work(const int matrix_layout, const int n, const int nrhs, double* a, const int lda, int* ipiv, double* b,
                                    const int ldb) {
    return scipy_LAPACKE_dgesv(matrix_layout, n, nrhs, a, lda, ipiv, b, ldb);
}

/* ------------------------------------------------------------------ */
/* Thread control (OpenBLAS-family API, scipy-mangled)                 */
/* State is shared between the width surfaces, as in a real provider   */
/* loaded once into a process.                                         */
/* ------------------------------------------------------------------ */

static int tp_num_threads = 4;

extern void scipy_openblas_set_num_threads(int n) { tp_num_threads = n; }
extern int scipy_openblas_get_num_threads(void) { return tp_num_threads; }
extern void scipy_openblas_set_num_threads64_(int n) { tp_num_threads = n; }
extern int scipy_openblas_get_num_threads64_(void) { return tp_num_threads; }

/* ------------------------------------------------------------------ */
/* LP64 surface: scipy_cblas_*                                         */
/* ------------------------------------------------------------------ */

extern float scipy_cblas_sdot(const int N, const float* X, const int incX, const float* Y, const int incY) {
    return sdot_impl(N, X, incX, Y, incY);
}
extern double scipy_cblas_ddot(const int N, const double* X, const int incX, const double* Y, const int incY) {
    return ddot_impl(N, X, incX, Y, incY);
}
extern void scipy_cblas_daxpy(const int N, const double alpha, const double* X, const int incX, double* Y, const int incY) {
    daxpy_impl(N, alpha, X, incX, Y, incY);
}
extern double scipy_cblas_dnrm2(const int N, const double* X, const int incX) { return dnrm2_impl(N, X, incX); }
extern double scipy_cblas_dasum(const int N, const double* X, const int incX) { return dasum_impl(N, X, incX); }
extern size_t scipy_cblas_idamax(const int N, const double* X, const int incX) { return idamax_impl(N, X, incX); }
extern void scipy_cblas_zaxpy(const int N, const void* alpha, const void* X, const int incX, void* Y, const int incY) {
    zaxpy_impl(N, (const double*)alpha, (const double*)X, incX, (double*)Y, incY);
}
extern void scipy_cblas_dgemv(const int order, const int TransA, const int M, const int N, const double alpha, const double* A,
                              const int lda, const double* X, const int incX, const double beta, double* Y, const int incY) {
    (void)order;
    (void)TransA;
    dgemv_impl(M, N, alpha, A, lda, X, incX, beta, Y, incY);
}
extern void scipy_cblas_dger(const int order, const int M, const int N, const double alpha, const double* X, const int incX,
                             const double* Y, const int incY, double* A, const int lda) {
    (void)order;
    dger_impl(M, N, alpha, X, incX, Y, incY, A, lda);
}
extern void scipy_cblas_sgemm(const int Order, const int TransA, const int TransB, const int M, const int N, const int K, const float alpha,
                              const float* A, const int lda, const float* B, const int ldb, const float beta, float* C, const int ldc) {
    (void)Order;
    (void)TransA;
    (void)TransB;
    sgemm_impl(M, N, K, alpha, A, lda, B, ldb, beta, C, ldc);
}
extern void scipy_cblas_dgemm(const int Order, const int TransA, const int TransB, const int M, const int N, const int K,
                              const double alpha, const double* A, const int lda, const double* B, const int ldb, const double beta,
                              double* C, const int ldc) {
    (void)Order;
    (void)TransA;
    (void)TransB;
    dgemm_impl(M, N, K, alpha, A, lda, B, ldb, beta, C, ldc);
}

/* ------------------------------------------------------------------ */
/* Alternate mangled surface: alt_cblas_*                              */
/*                                                                      */
/* The same library reachable under a second prefix, returning          */
/* deliberately different values. Lets a test prove that replacing a    */
/* provider really does re-resolve the weak stubs instead of reusing a  */
/* cached function pointer.                                             */
/* ------------------------------------------------------------------ */

extern double alt_cblas_ddot(const int N, const double* X, const int incX, const double* Y, const int incY) {
    return 2.0 * ddot_impl(N, X, incX, Y, incY);
}

extern double alt_cblas_dasum(const int N, const double* X, const int incX) { return 2.0 * dasum_impl(N, X, incX); }

/* ------------------------------------------------------------------ */
/* Garbage-result surface: junk_cblas_*                                */
/*                                                                      */
/* An index-returning routine whose result has junk in the upper 32     */
/* bits, as a provider with a 32-bit index may leave in the return      */
/* register. The LP64 stub must keep only the low half; the ILP64 stub  */
/* must pass a genuine 64-bit result through untouched.                 */
/* ------------------------------------------------------------------ */

#define JUNK_HIGH ((size_t)0xDEADBEEF00000000ULL)

extern double junk_cblas_ddot(const int N, const double* X, const int incX, const double* Y, const int incY) {
    return ddot_impl(N, X, incX, Y, incY);
}
extern size_t junk_cblas_idamax(const int N, const double* X, const int incX) { return JUNK_HIGH | idamax_impl(N, X, incX); }
extern double junk_cblas_ddot64_(const i64 N, const double* X, const i64 incX, const double* Y, const i64 incY) {
    return ddot_impl(N, X, incX, Y, incY);
}
extern size_t junk_cblas_idamax64_(const i64 N, const double* X, const i64 incX) { return JUNK_HIGH | idamax_impl(N, X, incX); }

/* ------------------------------------------------------------------ */
/* ILP64 surface: scipy_cblas_*64_                                     */
/* ------------------------------------------------------------------ */

extern float scipy_cblas_sdot64_(const i64 N, const float* X, const i64 incX, const float* Y, const i64 incY) {
    return sdot_impl(N, X, incX, Y, incY);
}
extern double scipy_cblas_ddot64_(const i64 N, const double* X, const i64 incX, const double* Y, const i64 incY) {
    return ddot_impl(N, X, incX, Y, incY);
}
extern void scipy_cblas_daxpy64_(const i64 N, const double alpha, const double* X, const i64 incX, double* Y, const i64 incY) {
    daxpy_impl(N, alpha, X, incX, Y, incY);
}
extern double scipy_cblas_dnrm264_(const i64 N, const double* X, const i64 incX) { return dnrm2_impl(N, X, incX); }
extern double scipy_cblas_dasum64_(const i64 N, const double* X, const i64 incX) { return dasum_impl(N, X, incX); }
extern size_t scipy_cblas_idamax64_(const i64 N, const double* X, const i64 incX) { return idamax_impl(N, X, incX); }
extern void scipy_cblas_zaxpy64_(const i64 N, const void* alpha, const void* X, const i64 incX, void* Y, const i64 incY) {
    zaxpy_impl(N, (const double*)alpha, (const double*)X, incX, (double*)Y, incY);
}
/* CBLAS enum parameters stay `int` in ILP64 builds; only index integers widen. */
extern void scipy_cblas_dgemv64_(const int order, const int TransA, const i64 M, const i64 N, const double alpha, const double* A,
                                 const i64 lda, const double* X, const i64 incX, const double beta, double* Y, const i64 incY) {
    (void)order;
    (void)TransA;
    dgemv_impl(M, N, alpha, A, lda, X, incX, beta, Y, incY);
}
extern void scipy_cblas_dger64_(const int order, const i64 M, const i64 N, const double alpha, const double* X, const i64 incX,
                                const double* Y, const i64 incY, double* A, const i64 lda) {
    (void)order;
    dger_impl(M, N, alpha, X, incX, Y, incY, A, lda);
}
extern void scipy_cblas_sgemm64_(const int Order, const int TransA, const int TransB, const i64 M, const i64 N, const i64 K,
                                 const float alpha, const float* A, const i64 lda, const float* B, const i64 ldb, const float beta,
                                 float* C, const i64 ldc) {
    (void)Order;
    (void)TransA;
    (void)TransB;
    sgemm_impl(M, N, K, alpha, A, lda, B, ldb, beta, C, ldc);
}
extern void scipy_cblas_dgemm64_(const int Order, const int TransA, const int TransB, const i64 M, const i64 N, const i64 K,
                                 const double alpha, const double* A, const i64 lda, const double* B, const i64 ldb, const double beta,
                                 double* C, const i64 ldc) {
    (void)Order;
    (void)TransA;
    (void)TransB;
    dgemm_impl(M, N, K, alpha, A, lda, B, ldb, beta, C, ldc);
}
