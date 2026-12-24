/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_swap_provider.c
 * @brief Swap-test fixture provider, built twice (FX_TAG=1 and FX_TAG=2) so a test can tell which
 *        provider served each call.
 *
 * Symbol mangling: prefix `fx_`, ILP64 suffix `64_` (scipy-openblas style).
 *   cblas_ddot     returns FX_TAG times the dot product
 *   LAPACKE_dgesv  returns 100 * FX_TAG and touches nothing
 *   LAPACKE_dgetrf returns 0 (Swap prepare's "serves some LAPACKE" probe)
 * plus an OpenBLAS-family thread-control pair per width, so Swap prepare
 * detects thread control and applies the requested count, and a plain-named
 * `openblas_get_num_threads` (1000 + FX_TAG) that mangling never reaches.
 */
/* NOLINTBEGIN(misc-use-internal-linkage,readability-non-const-parameter): a fixture shared library: these functions are its exported ABI; signatures match the reference BLAS/LAPACK prototypes */
#include <stdatomic.h>

typedef long long i64;

#ifndef FX_TAG
#error "FX_TAG must be defined (1 or 2)"
#endif

/* Both widths of one library share this, as a real provider's pool would; two
 * Slots may set it from different threads. */
static atomic_int fx_threads = 1;

static double ddot_impl(i64 n, const double* x, i64 incx, const double* y, i64 incy) {
    double acc = 0.0;
    for (i64 i = 0; i < n; ++i) {
        acc += x[i * incx] * y[i * incy];
    }
    return FX_TAG * acc;
}

double fx_cblas_ddot(const int N, const double* X, const int incX, const double* Y, const int incY) {
    return ddot_impl(N, X, incX, Y, incY);
}

double fx_cblas_ddot64_(const i64 N, const double* X, const i64 incX, const double* Y, const i64 incY) {
    return ddot_impl(N, X, incX, Y, incY);
}

int fx_LAPACKE_dgesv(int layout, int n, int nrhs, double* a, int lda, int* ipiv, double* b, int ldb) {
    (void)layout, (void)n, (void)nrhs, (void)a, (void)lda, (void)ipiv, (void)b, (void)ldb;
    return (i64)100 * FX_TAG;
}

i64 fx_LAPACKE_dgesv64_(int layout, i64 n, i64 nrhs, double* a, i64 lda, i64* ipiv, double* b, i64 ldb) {
    (void)layout, (void)n, (void)nrhs, (void)a, (void)lda, (void)ipiv, (void)b, (void)ldb;
    return (i64)100 * FX_TAG;
}

/* So Swap prepare sees a provider that serves LAPACKE (it probes dgetrf). */
/* NOLINTBEGIN(readability-non-const-parameter): the LAPACKE signature */
int fx_LAPACKE_dgetrf(int layout, int m, int n, double* a, int lda, int* ipiv) {
    (void)layout, (void)m, (void)n, (void)a, (void)lda, (void)ipiv;
    return 0;
}

i64 fx_LAPACKE_dgetrf64_(int layout, i64 m, i64 n, double* a, i64 lda, i64* ipiv) {
    (void)layout, (void)m, (void)n, (void)a, (void)lda, (void)ipiv;
    return 0;
}
/* NOLINTEND(readability-non-const-parameter) */

void fx_openblas_set_num_threads(int n) { atomic_store(&fx_threads, n); }
int fx_openblas_get_num_threads(void) { return atomic_load(&fx_threads); }
void fx_openblas_set_num_threads64_(int n) { atomic_store(&fx_threads, n); }
int fx_openblas_get_num_threads64_(void) { return atomic_load(&fx_threads); }

/* A provider-native extension under its own plain name, which Symbol mangling
 * never produces (raw lookup returns it verbatim): 1000 + FX_TAG. */
int openblas_get_num_threads(void) { return 1000 + FX_TAG; }
/* NOLINTEND(misc-use-internal-linkage,readability-non-const-parameter) */
