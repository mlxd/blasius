/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file fake_openblas.c
 * @brief A fake static OpenBLAS (plain names, LP64) for the static link tests.
 *
 * Built as a static archive per FX_TAG, and once as a runtime-loadable module
 * named libopenblas.so.
 *
 * cblas_ddot returns FX_TAG * 1000 plus the dot product, so a test can tell
 * which copy served a call. It has no cblas_dasum and no LAPACKE: those are
 * Gaps. gotoblas_init and the OpenBLAS thread control are here, so prepare's
 * init hook and thread-control detection have something to find in the
 * registered table. Registered as mkl instead (tag 6), it shows that the
 * preset's prime hook (a length-1 cblas_ddot) does not run.
 */
#ifndef FX_TAG
#error "FX_TAG must be set"
#endif

static int g_threads = 1;
static int g_init_calls = 0;
static int g_ddot_calls = 0;

double cblas_ddot(int n, const double* x, int incx, const double* y, int incy) {
    ++g_ddot_calls;
    double s = 0.0;
    for (int i = 0; i < n; ++i) {
        s += x[i * incx] * y[i * incy];
    }
    return FX_TAG * 1000.0 + s;
}

void gotoblas_init(void) { ++g_init_calls; }

void openblas_set_num_threads(int n) { g_threads = n; }
int openblas_get_num_threads(void) { return g_threads; }
int openblas_get_parallel(void) { return 1; } /* pthreads */

/* One of the provider's internals: a shared Consumer that links the archive
 * with --exclude-libs must not export it. */
int fx_internal_helper(void) { return FX_TAG; }

/* Test hooks, referenced only by test programs that link the archive
 * whole-archive anyway. */
int fx_init_calls(void) { return g_init_calls; }
int fx_threads(void) { return g_threads; }
int fx_ddot_calls(void) { return g_ddot_calls; }
