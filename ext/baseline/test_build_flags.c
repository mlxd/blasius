/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_build_flags.c
 * @brief Shipped baseline: the pinned build flags, read back from the built
 *        libraries.
 *
 * For each width, through the renamed OpenBLAS entry points:
 *
 * - openblas_get_config() reports MAX_THREADS=64: NUM_THREADS is pinned, never
 *   the core count of the machine that built it (or 0 for a cross build). A
 *   serial build reports SINGLE_THREADED and USE_LOCKING instead.
 * - openblas_get_parallel() is the threading variant that was configured
 *   (EXPECT_PARALLEL: 0 serial, 1 pthreads, 2 openmp).
 * - A threaded variant runs a dgemm on more than one thread: other threads
 *   than the caller gain CPU time while it runs (getrusage, so it works under
 *   qemu-user, whose guest threads are host threads). The thread count comes
 *   from OPENBLAS_NUM_THREADS / OMP_NUM_THREADS (the CTest environment); the
 *   test never calls openblas_set_num_threads, which an OpenMP build must not
 *   get.
 * - The serial variant starts no thread: after a dgemm the process still has
 *   one (Linux: /proc/self/task).
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

#ifndef EXPECT_PARALLEL
#error "EXPECT_PARALLEL must be the expected openblas_get_parallel() value"
#endif

/** @brief CblasColMajor and CblasNoTrans, spelled here so the test needs no CBLAS header. */
enum { COL_MAJOR = 102, NO_TRANS = 111 };

/** @brief Declare one width's renamed config queries and cblas_dgemm, with integer type @p I. */
#define DECLARE_WIDTH(W, I)                                                              \
    char *blasius_##W##_openblas_get_config(void);                                      \
    int blasius_##W##_openblas_get_parallel(void);                                      \
    int blasius_##W##_openblas_get_num_threads(void);                                   \
    void blasius_##W##_cblas_dgemm(int layout, int ta, int tb, I m, I n, I k,           \
                                   double alpha, const double *a, I lda,                \
                                   const double *b, I ldb, double beta, double *c,      \
                                   I ldc);

DECLARE_WIDTH(lp64, int32_t)
DECLARE_WIDTH(ilp64, int64_t)

/** @brief One width's entry points, so both widths share the checks below. */
struct width {
    const char *name;
    char *(*get_config)(void);
    int (*get_parallel)(void);
    int (*get_num_threads)(void);
    void (*dgemm)(int n, const double *a, const double *b, double *c);
};

/** @brief Define dgemm_<W>: C = A * B for square column-major n x n matrices at width @p W. */
#define DEFINE_DGEMM(W, I)                                                               \
    static void dgemm_##W(int n, const double *a, const double *b, double *c) {          \
        blasius_##W##_cblas_dgemm(COL_MAJOR, NO_TRANS, NO_TRANS, n, n, n, 1.0, a, n, b,  \
                                  n, 0.0, c, n);                                         \
    }

DEFINE_DGEMM(lp64, int32_t)
DEFINE_DGEMM(ilp64, int64_t)

/** @brief CPU seconds used by @p who (RUSAGE_SELF: the process; RUSAGE_THREAD: this thread). */
static double cpu_seconds(int who) {
    struct rusage ru;
    if (getrusage(who, &ru) != 0) return -1.0;
    return (double)(ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) +
           1e-6 * (double)(ru.ru_utime.tv_usec + ru.ru_stime.tv_usec);
}

/** @brief Monotonic wall-clock seconds. */
static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + 1e-9 * (double)ts.tv_nsec;
}

/** @brief Threads of this process (Linux /proc/self/task), or -1 where it cannot be counted. */
static int thread_count(void) {
    DIR *d = opendir("/proc/self/task");
    if (d == NULL) return -1;
    int n = 0;
    for (struct dirent *e = readdir(d); e != NULL; e = readdir(d)) n += e->d_name[0] != '.';
    closedir(d);
    return n;
}

/** @brief Matrix order of the dgemm: large enough that OpenBLAS splits it over threads. */
enum { N = 256 };

/** @brief Run dgemm at @p w until other threads have used CPU time (or 60 s pass); check the result. */
static int check_threaded_dgemm(const struct width *w) {
    static double a[N * N], b[N * N], c[N * N];
    for (int i = 0; i < N * N; ++i) {
        a[i] = 1.0 + i % 3;
        b[i] = 1.0;
    }
    const double self0 = cpu_seconds(RUSAGE_SELF), main0 = cpu_seconds(RUSAGE_THREAD);
    const double start = now();
    double others = 0.0;
    int runs = 0;
    while (others < 0.02 && now() - start < 60.0) {
        w->dgemm(N, a, b, c);
        ++runs;
        others = (cpu_seconds(RUSAGE_SELF) - self0) - (cpu_seconds(RUSAGE_THREAD) - main0);
    }
    /* B is all ones, so every column of C holds A's row sums; check two entries. */
    double row0 = 0.0, row1 = 0.0;
    for (int k = 0; k < N; ++k) {
        row0 += a[0 + k * N];
        row1 += a[1 + k * N];
    }
    if (fabs(c[0] - row0) > 1e-9 || fabs(c[1 + (N - 1) * N] - row1) > 1e-9) {
        fprintf(stderr, "%s: dgemm wrong: %g (want %g), %g (want %g)\n", w->name, c[0], row0,
                c[1 + (N - 1) * N], row1);
        return 1;
    }
    printf("%s: %d dgemm(%d) on %d threads; other threads used %.3f s CPU\n", w->name, runs,
           N, w->get_num_threads(), others);
    if (w->get_num_threads() < 2 || others < 0.02) {
        fprintf(stderr, "%s: dgemm ran on one thread only\n", w->name);
        return 1;
    }
    return 0;
}

/** @brief Every check for one width; returns the number that failed. */
static int check_width(const struct width *w) {
    int failed = 0;
    const char *config = w->get_config();
    printf("%s: %s\n", w->name, config);
    /* A serial build reports SINGLE_THREADED (and its locking) instead of a thread cap. */
    const char *want_config[] = {EXPECT_PARALLEL != 0 ? " MAX_THREADS=64" : " SINGLE_THREADED",
                                 EXPECT_PARALLEL != 0 ? "" : " USE_LOCKING"};
    for (size_t i = 0; i < sizeof want_config / sizeof want_config[0]; ++i) {
        if (strstr(config, want_config[i]) == NULL) {
            fprintf(stderr, "%s: openblas_get_config() does not report%s\n", w->name, want_config[i]);
            ++failed;
        }
    }
    const int parallel = w->get_parallel();
    printf("%s: openblas_get_parallel() = %d\n", w->name, parallel);
    if (parallel != EXPECT_PARALLEL) {
        fprintf(stderr, "%s: openblas_get_parallel() is %d, expected %d\n", w->name, parallel,
                EXPECT_PARALLEL);
        ++failed;
    }
    if (EXPECT_PARALLEL != 0) {
        failed += check_threaded_dgemm(w);
    } else {
        static double a[N * N], b[N * N], c[N * N];
        w->dgemm(N, a, b, c);
        const int threads = thread_count();
        printf("%s: %d thread(s) after dgemm\n", w->name, threads);
        if (threads > 1) {
            fprintf(stderr, "%s: the serial variant started worker threads\n", w->name);
            ++failed;
        }
    }
    return failed;
}

/** @brief Check both widths. */
int main(void) {
    const struct width widths[] = {
        {"lp64", blasius_lp64_openblas_get_config, blasius_lp64_openblas_get_parallel,
         blasius_lp64_openblas_get_num_threads, dgemm_lp64},
        {"ilp64", blasius_ilp64_openblas_get_config, blasius_ilp64_openblas_get_parallel,
         blasius_ilp64_openblas_get_num_threads, dgemm_ilp64},
    };
    int failed = 0;
    for (size_t i = 0; i < sizeof widths / sizeof widths[0]; ++i) failed += check_width(&widths[i]);
    return failed != 0;
}
