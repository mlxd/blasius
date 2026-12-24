/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_two_widths.c
 * @brief Shipped baseline: both widths in one process, used concurrently.
 *
 * Links libblasius_openblas_lp64 and libblasius_openblas_ilp64 together (their
 * exports carry the blasius_lp64_ / blasius_ilp64_ mangling presets, so
 * nothing clashes) and runs ddot (CBLAS and Fortran names) and LAPACKE dgesv
 * from each width on several threads at once. dgesv's pivot array also checks
 * the integer width: an LP64 library writing into an int64_t array leaves
 * out-of-range values.
 */
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/** @brief LAPACK_COL_MAJOR's value, spelled here so the test needs no LAPACKE header. */
#define LAYOUT_COL_MAJOR 102

/** @brief Declare one width's prefixed ddot (CBLAS and Fortran) and LAPACKE_dgesv, with integer type @p I. */
#define DECLARE_WIDTH(W, I)                                                              \
    double blasius_##W##_cblas_ddot(I n, const double *x, I incx, const double *y,       \
                                    I incy);                                             \
    double blasius_##W##_ddot_(const I *n, const double *x, const I *incx,               \
                               const double *y, const I *incy);                          \
    I blasius_##W##_LAPACKE_dgesv(int layout, I n, I nrhs, double *a, I lda, I *ipiv,     \
                                  double *b, I ldb);

DECLARE_WIDTH(lp64, int32_t)
DECLARE_WIDTH(ilp64, int64_t)

/** @brief Problem sizes, iterations per thread, and threads per width. */
enum { N_DOT = 1000, N_SV = 64, ITERS = 200, THREADS_PER_WIDTH = 2 };

/** @brief Releases every worker at once, so the two widths really run concurrently.
 *         A counter, because macOS has no pthread_barrier_t. */
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t opened = PTHREAD_COND_INITIALIZER;
static int awaited = 2 * THREADS_PER_WIDTH;

/** @brief Wait until every worker has called this. */
static void wait_for_all(void) {
    pthread_mutex_lock(&gate);
    if (--awaited == 0) pthread_cond_broadcast(&opened);
    while (awaited > 0) pthread_cond_wait(&opened, &gate);
    pthread_mutex_unlock(&gate);
}

/* Diagonally dominant A with x_true = (1, 2, ..., n); b = A x_true. */
static void make_system(int n, double *a, double *b) {
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i)
            a[i + j * n] = (i == j) ? 2.0 * n : 1.0 / (1.0 + i + 2.0 * j);
    for (int i = 0; i < n; ++i) {
        b[i] = 0.0;
        for (int j = 0; j < n; ++j) b[i] += a[i + j * n] * (j + 1.0);
    }
}

/** @brief Define worker_<W>: ITERS rounds of ddot and dgesv at width @p W, checking each result. */
#define DEFINE_WORKER(W, I)                                                              \
    static void *worker_##W(void *arg) {                                                 \
        (void)arg;                                                                       \
        double x[N_DOT], y[N_DOT], a[N_SV * N_SV], b[N_SV];                              \
        I ipiv[N_SV];                                                                    \
        double expect = 0.0;                                                             \
        for (int i = 0; i < N_DOT; ++i) {                                                \
            x[i] = 0.5 + i % 7;                                                          \
            y[i] = 1.0 - i % 5;                                                          \
            expect += x[i] * y[i];                                                       \
        }                                                                                \
        wait_for_all();                                                                  \
        for (int it = 0; it < ITERS; ++it) {                                             \
            I n = N_DOT, one = 1;                                                        \
            double d1 = blasius_##W##_cblas_ddot(n, x, 1, y, 1);                         \
            double d2 = blasius_##W##_ddot_(&n, x, &one, y, &one);                       \
            if (fabs(d1 - expect) > 1e-9 || fabs(d2 - expect) > 1e-9) {                  \
                fprintf(stderr, #W ": ddot %g / %g, expected %g\n", d1, d2, expect);     \
                return (void *)1;                                                        \
            }                                                                            \
            make_system(N_SV, a, b);                                                     \
            I info = blasius_##W##_LAPACKE_dgesv(LAYOUT_COL_MAJOR, N_SV, 1, a, N_SV,     \
                                                 ipiv, b, N_SV);                         \
            if (info != 0) {                                                             \
                fprintf(stderr, #W ": dgesv info %lld\n", (long long)info);              \
                return (void *)1;                                                        \
            }                                                                            \
            for (int i = 0; i < N_SV; ++i) {                                             \
                if (fabs(b[i] - (i + 1.0)) > 1e-9 || ipiv[i] < 1 || ipiv[i] > N_SV) {    \
                    fprintf(stderr, #W ": dgesv x[%d]=%g ipiv=%lld\n", i, b[i],          \
                            (long long)ipiv[i]);                                         \
                    return (void *)1;                                                    \
                }                                                                        \
            }                                                                            \
        }                                                                                \
        return NULL;                                                                     \
    }

DEFINE_WORKER(lp64, int32_t)
DEFINE_WORKER(ilp64, int64_t)

/** @brief Start THREADS_PER_WIDTH workers per width and fail if any of them saw a wrong result. */
int main(void) {
    pthread_t th[2 * THREADS_PER_WIDTH];
    for (int t = 0; t < THREADS_PER_WIDTH; ++t) {
        pthread_create(&th[2 * t], NULL, worker_lp64, NULL);
        pthread_create(&th[2 * t + 1], NULL, worker_ilp64, NULL);
    }
    int failed = 0;
    for (int t = 0; t < 2 * THREADS_PER_WIDTH; ++t) {
        void *rc = NULL;
        pthread_join(th[t], &rc);
        failed |= rc != NULL;
    }
    if (failed) return 1;
    printf("lp64 + ilp64: ddot and dgesv correct on %d concurrent threads\n",
           2 * THREADS_PER_WIDTH);
    return 0;
}
