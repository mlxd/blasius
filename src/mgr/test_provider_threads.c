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
extern int fxt_read(int kind) {
    return (kind == kOmp || kind == kBliLocal || kind == kFla || kind == kAccel) ? t_value[kind] : atomic_load(&g_value[kind]);
}
/** @brief How many times a setter ran, on any thread. */
extern int fxt_calls(int kind) { return atomic_load(&g_calls[kind]); }
/** @brief Forget every recorded call and value (this thread's included). */
extern void fxt_reset(void) {
    for (int k = 0; k < kKinds; ++k) {
        atomic_store(&g_calls[k], 0);
        atomic_store(&g_value[k], 0);
        t_value[k] = 0;
    }
}
extern void fxt_set_model(int model) { atomic_store(&g_model, model); }

extern double fxt_cblas_ddot(const int N, const double* X, const int incX, const double* Y, const int incY) {
    double acc = 0.0;
    for (int i = 0; i < N; ++i) {
        acc += X[(ptrdiff_t)i * incX] * Y[(ptrdiff_t)i * incY];
    }
    return acc;
}
extern double fxt_cblas_ddot64_(const i64 N, const double* X, const i64 incX, const double* Y, const i64 incY) {
    double acc = 0.0;
    for (i64 i = 0; i < N; ++i) {
        acc += X[(ptrdiff_t)i * incX] * Y[(ptrdiff_t)i * incY];
    }
    return acc;
}

extern int fxt_openblas_get_parallel(void) { return atomic_load(&g_model); }
extern int fxt_openblas_get_parallel64_(void) { return atomic_load(&g_model); }
extern void fxt_openblas_set_num_threads(int n) { record(kOpenblas, n, 0); }
extern int fxt_openblas_get_num_threads(void) { return atomic_load(&g_value[kOpenblas]); }
extern void fxt_openblas_set_num_threads64_(int n) { record(kOpenblas, n, 0); }
extern int fxt_openblas_get_num_threads64_(void) { return atomic_load(&g_value[kOpenblas]); }

extern void MKL_Set_Num_Threads(int n) { record(kMkl, n, 0); }
extern int MKL_Get_Max_Threads(void) { return atomic_load(&g_value[kMkl]); }

extern void omp_set_num_threads(int n) { record(kOmp, n, 1); }
extern int omp_get_max_threads(void) { return t_value[kOmp]; }

extern void bli_thread_set_num_threads(int n) { record(kBliGlobal, n, 0); }
extern void bli_thread_set_num_threads_local(int n) { record(kBliLocal, n, 1); }
extern int bli_thread_get_num_threads(void) { return atomic_load(&g_value[kBliGlobal]); }
extern int fla_thread_get_num_threads(void) { return t_value[kFla]; }
extern void fla_thread_set_num_threads(int n) { record(kFla, n, 1); }

/* BLAS_THREADING_MULTI_THREADED = 0, BLAS_THREADING_SINGLE_THREADED = 1 */
extern int BLASSetThreading(int mode) {
    record(kAccel, mode, 1);
    return 0;
}
