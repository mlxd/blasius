// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_provider_openmp.c
 * @brief Test-fixture provider modelling an OpenMP-threaded OpenBLAS.
 *
 * Distribution OpenBLAS packages are frequently built against OpenMP rather
 * than pthreads. Such a build still exports openblas_set_num_threads, but it
 * does nothing there, and openblas_get_num_threads keeps reporting the value
 * it was handed — so a dispatcher that binds that pair sees a successful
 * set/get roundtrip while the library goes on using every core. Only
 * openblas_get_parallel() tells the two builds apart (0 sequential,
 * 1 pthreads, 2 OpenMP).
 *
 * This fixture reproduces that exactly: the OpenBLAS setter is inert and its
 * getter is a lie, while the OpenMP pair holds the real count. A dispatcher
 * that picks the wrong family therefore fails an observable assertion rather
 * than merely being suboptimal.
 */
// NOLINTBEGIN(misc-use-internal-linkage): a fixture shared library: these functions are its exported ABI
#include <stddef.h>

typedef long long i64;

/* ------------------------------------------------------------------ */
/* Minimal CBLAS surface, scipy-mangled                                */
/* ------------------------------------------------------------------ */

double scipy_cblas_ddot(const int N, const double* X, const int incX, const double* Y, const int incY) {
    double acc = 0.0;
    for (int i = 0; i < N; ++i) {
        acc += X[(ptrdiff_t)i * incX] * Y[(ptrdiff_t)i * incY];
    }
    return acc;
}

double scipy_cblas_ddot64_(const i64 N, const double* X, const i64 incX, const double* Y, const i64 incY) {
    double acc = 0.0;
    for (i64 i = 0; i < N; ++i) {
        acc += X[(ptrdiff_t)i * incX] * Y[(ptrdiff_t)i * incY];
    }
    return acc;
}

/* ------------------------------------------------------------------ */
/* Threading model: OpenMP                                             */
/* ------------------------------------------------------------------ */

int scipy_openblas_get_parallel(void) { return 2; }
int scipy_openblas_get_parallel64_(void) { return 2; }

/* Inert, exactly as in a real OpenMP build. The getter reports a fixed
 * high count so that binding this pair cannot accidentally satisfy a
 * set-then-get assertion. */
void scipy_openblas_set_num_threads(int n) { (void)n; }
int scipy_openblas_get_num_threads(void) { return 16; }
void scipy_openblas_set_num_threads64_(int n) { (void)n; }
int scipy_openblas_get_num_threads64_(void) { return 16; }

/* The API that actually works for this build. */
static int omp_threads = 16;

void omp_set_num_threads(int n) { omp_threads = n; }
int omp_get_max_threads(void) { return omp_threads; }
// NOLINTEND(misc-use-internal-linkage)
