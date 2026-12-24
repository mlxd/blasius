/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_gap_provider.c
 * @brief Gap-test fixture provider, built twice with a different routine coverage.
 *
 *   GAP_ROLE_ACTIVE   prefix `fxa_`: cblas_ddot, cblas_dasum.
 *                     Lacks cblas_drotmg and LAPACKE_dgesv, so both are Gaps.
 *   GAP_ROLE_BASELINE prefix `fxb_`: cblas_ddot, cblas_drotmg, cblas_dscal,
 *                     LAPACKE_dgesv.
 *                     Lacks cblas_dasum, so a routine the baseline cannot
 *                     serve exists too.
 *
 * cblas_dnrm2 is in neither, so it is Unserved; so are LAPACKE_dgesvxx and
 * LAPACKE_dlange. Both export
 * LAPACKE_dgetrf, so neither is a provider that serves no LAPACKE (which
 * Swap prepare warns about, and refuses under on_missing=abort).
 *
 * ILP64 symbols use the scipy-openblas spelling (`64_` suffix). Results are
 * distinguishable by role: ddot returns 3 or 30, dgesv returns 200, and
 * drotmg stores the provider's current thread count in P[0], which lets a
 * test see that the requested count reached the library before its first call.
 * Both roles export an OpenBLAS-family thread-control pair.
 */
/* NOLINTBEGIN(misc-use-internal-linkage,readability-non-const-parameter): a fixture shared library: these functions are its exported ABI; signatures match the reference BLAS/LAPACK prototypes */
#include <stdatomic.h>
#include <stddef.h>

typedef long long i64;

#ifdef GAP_ROLE_ACTIVE
#define SYM(name)   fxa_##name
#define SYM64(name) fxa_##name##64_
#define DDOT_SCALE  1.0
#elif defined(GAP_ROLE_BASELINE)
#define SYM(name)   fxb_##name
#define SYM64(name) fxb_##name##64_
#define DDOT_SCALE  10.0
#else
#error "define GAP_ROLE_ACTIVE or GAP_ROLE_BASELINE"
#endif

static atomic_int fx_threads = 1;

static double ddot_impl(i64 n, const double* x, i64 incx, const double* y, i64 incy) {
    double acc = 0.0;
    for (i64 i = 0; i < n; ++i) {
        acc += x[i * incx] * y[i * incy];
    }
    return DDOT_SCALE * acc;
}

double SYM(cblas_ddot)(const int N, const double* X, const int incX, const double* Y, const int incY) {
    return ddot_impl(N, X, incX, Y, incY);
}
double SYM64(cblas_ddot)(const i64 N, const double* X, const i64 incX, const double* Y, const i64 incY) {
    return ddot_impl(N, X, incX, Y, incY);
}

/* NOLINTBEGIN(readability-non-const-parameter): the LAPACKE signature */
int SYM(LAPACKE_dgetrf)(int layout, int m, int n, double* a, int lda, int* ipiv) {
    (void)layout, (void)m, (void)n, (void)a, (void)lda, (void)ipiv;
    return 0;
}
i64 SYM64(LAPACKE_dgetrf)(int layout, i64 m, i64 n, double* a, i64 lda, i64* ipiv) {
    (void)layout, (void)m, (void)n, (void)a, (void)lda, (void)ipiv;
    return 0;
}
/* NOLINTEND(readability-non-const-parameter) */

#ifdef GAP_ROLE_ACTIVE

static double dasum_impl(i64 n, const double* x, i64 incx) {
    double acc = 0.0;
    for (i64 i = 0; i < n; ++i) {
        acc += x[i * incx] < 0 ? -x[i * incx] : x[i * incx];
    }
    return acc;
}
double SYM(cblas_dasum)(const int N, const double* X, const int incX) { return dasum_impl(N, X, incX); }
double SYM64(cblas_dasum)(const i64 N, const double* X, const i64 incX) { return dasum_impl(N, X, incX); }

#else

void SYM(cblas_drotmg)(double* d1, double* d2, double* b1, const double b2, double* P) {
    (void)d1, (void)d2, (void)b1, (void)b2;
    P[0] = (double)atomic_load(&fx_threads);
}
void SYM64(cblas_drotmg)(double* d1, double* d2, double* b1, const double b2, double* P) { SYM(cblas_drotmg)(d1, d2, b1, b2, P); }

/* Only here so the death tests have a Gap routine the stub tests never fill. */
void SYM(cblas_dscal)(const int N, const double alpha, double* X, const int incX) {
    for (int i = 0; i < N; ++i) {
        X[(ptrdiff_t)i * incX] *= alpha;
    }
}
void SYM64(cblas_dscal)(const i64 N, const double alpha, double* X, const i64 incX) {
    for (i64 i = 0; i < N; ++i) {
        X[(ptrdiff_t)i * incX] *= alpha;
    }
}

int SYM(LAPACKE_dgesv)(int layout, int n, int nrhs, double* a, int lda, int* ipiv, double* b, int ldb) {
    (void)layout, (void)n, (void)nrhs, (void)a, (void)lda, (void)ipiv, (void)b, (void)ldb;
    return 200;
}
i64 SYM64(LAPACKE_dgesv)(int layout, i64 n, i64 nrhs, double* a, i64 lda, i64* ipiv, double* b, i64 ldb) {
    (void)layout, (void)n, (void)nrhs, (void)a, (void)lda, (void)ipiv, (void)b, (void)ldb;
    return 200;
}

#endif

void SYM(openblas_set_num_threads)(int n) { atomic_store(&fx_threads, n); }
int SYM(openblas_get_num_threads)(void) { return atomic_load(&fx_threads); }
void SYM64(openblas_set_num_threads)(int n) { atomic_store(&fx_threads, n); }
int SYM64(openblas_get_num_threads)(void) { return atomic_load(&fx_threads); }
/* NOLINTEND(misc-use-internal-linkage,readability-non-const-parameter) */
