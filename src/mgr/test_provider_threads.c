// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_provider_threads.c
 * @brief Test-fixture provider that records every thread-control setter.
 *
 * It exports each family's control API under its real name (`MKL_Set_Num_Threads`,
 * `omp_set_num_threads`, `bli_thread_set_num_threads[_local]`, `fla_thread_{get,set}_num_threads`,
 * `BLASSetThreading`) and the OpenBLAS pair under the `fxt_` prefix, and keeps what each did:
 * a process-wide value and a call count, and, for the setters that act on the calling thread, a
 * thread-local value. `fxt_cblas_ddot` is the one routine, so a call through BLASius reaches it.
 * The test reads the values back with fxt_read() and fxt_calls() on the thread it asks about.
 */
// NOLINTBEGIN(misc-use-internal-linkage): a fixture shared library: these functions are its exported ABI
#include <stdatomic.h>
#include <stddef.h>

typedef long long i64;

enum {
    kOpenblas = 0,
    kMkl,
    kOmp,
    kBliGlobal,
    kBliLocal,
    kFla,
    kAccel,
    kKinds,
};

static atomic_int g_value[kKinds];
static atomic_int g_calls[kKinds];
static _Thread_local int t_value[kKinds];
static atomic_int g_model = 1; /* openblas_get_parallel: 0 sequential, 1 pthreads, 2 OpenMP */

static void record(int kind, int n, int local) {
    atomic_fetch_add(&g_calls[kind], 1);
    if (local) {
        t_value[kind] = n;
    } else {
        atomic_store(&g_value[kind], n);
    }
}

/** @brief The value a setter left: this thread's for the per-thread kinds, the process-wide one otherwise. */
int fxt_read(int kind) {
    return (kind == kOmp || kind == kBliLocal || kind == kFla || kind == kAccel) ? t_value[kind] : atomic_load(&g_value[kind]);
}
/** @brief How many times a setter ran, on any thread. */
int fxt_calls(int kind) { return atomic_load(&g_calls[kind]); }
/** @brief Forget every recorded call and value (this thread's included). */
void fxt_reset(void) {
    for (int k = 0; k < kKinds; ++k) {
        atomic_store(&g_calls[k], 0);
        atomic_store(&g_value[k], 0);
        t_value[k] = 0;
    }
}
void fxt_set_model(int model) { atomic_store(&g_model, model); }

double fxt_cblas_ddot(const int N, const double* X, const int incX, const double* Y, const int incY) {
    double acc = 0.0;
    for (int i = 0; i < N; ++i) {
        acc += X[(ptrdiff_t)i * incX] * Y[(ptrdiff_t)i * incY];
    }
    return acc;
}
double fxt_cblas_ddot64_(const i64 N, const double* X, const i64 incX, const double* Y, const i64 incY) {
    double acc = 0.0;
    for (i64 i = 0; i < N; ++i) {
        acc += X[(ptrdiff_t)i * incX] * Y[(ptrdiff_t)i * incY];
    }
    return acc;
}

int fxt_openblas_get_parallel(void) { return atomic_load(&g_model); }
int fxt_openblas_get_parallel64_(void) { return atomic_load(&g_model); }
void fxt_openblas_set_num_threads(int n) { record(kOpenblas, n, 0); }
int fxt_openblas_get_num_threads(void) { return atomic_load(&g_value[kOpenblas]); }
void fxt_openblas_set_num_threads64_(int n) { record(kOpenblas, n, 0); }
int fxt_openblas_get_num_threads64_(void) { return atomic_load(&g_value[kOpenblas]); }

void MKL_Set_Num_Threads(int n) { record(kMkl, n, 0); }
int MKL_Get_Max_Threads(void) { return atomic_load(&g_value[kMkl]); }

void omp_set_num_threads(int n) { record(kOmp, n, 1); }
int omp_get_max_threads(void) { return t_value[kOmp]; }

void bli_thread_set_num_threads(int n) { record(kBliGlobal, n, 0); }
void bli_thread_set_num_threads_local(int n) { record(kBliLocal, n, 1); }
int bli_thread_get_num_threads(void) { return atomic_load(&g_value[kBliGlobal]); }
int fla_thread_get_num_threads(void) { return t_value[kFla]; }
void fla_thread_set_num_threads(int n) { record(kFla, n, 1); }

/* BLAS_THREADING_MULTI_THREADED = 0, BLAS_THREADING_SINGLE_THREADED = 1 */
int BLASSetThreading(int mode) {
    record(kAccel, mode, 1);
    return 0;
}
// NOLINTEND(misc-use-internal-linkage)
