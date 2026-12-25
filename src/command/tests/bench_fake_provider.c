// SPDX-License-Identifier: Apache-2.0
/**
 * @file bench_fake_provider.c
 * @brief Test-fixture provider of known speed for the tests of the `blasius` command.
 *
 * The tests copy it into a fake filesystem under a provider's file name
 * (`libmkl_rt.so.3` under `$MKLROOT/lib`, `libflame.so` under
 * `$AOCL_ROOT/lib_LP64`, on aarch64 `libarmpl_lp64_mp.so` under
 * `$ARMPL_DIR/lib`, `libopenblas.so.0` on `LD_LIBRARY_PATH`), so
 * discovery finds it for that word and `blasius` really loads (and `blasius
 * bench` times) it. The copy learns which word it stands for from its own file name.
 *
 * - **Known speed.** Each routine the bench times (cblas_dgemm and the
 *   LAPACKE dgetrf, dgeqrf, dsyevd, dgesdd) busy-waits
 *   `BENCH_FAKE_US_<WORD>` microseconds (WORD upper-cased: MKL, AOCL, ARMPL,
 *   OPENBLAS) and returns success, whatever the matrix size.
 * - **What it saw.** When `BENCH_FAKE_REPORT` names a file, loading appends
 *   one line: the word, the process id and the three thread variables
 *   `blasius bench` may set (`-` when unset).
 * - **A crash.** When `BENCH_FAKE_CRASH` names the word, loading aborts.
 *
 * Built twice: plain LP64 names only, and with `FAKE_WITH_64` also MKL's
 * `_64` ILP64 names.
 */
/* NOLINTBEGIN(misc-use-internal-linkage,readability-non-const-parameter,concurrency-mt-unsafe,clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling): a fixture shared library: these functions are its exported ABI with the CBLAS/LAPACKE signatures, and its constructor runs once, single-threaded, at load */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef long long i64;

/** @brief The word this copy stands for, from its file name; "unknown" when no rule matches. */
static const char* fake_word(void) {
    Dl_info info;
    if (dladdr((const void*)&fake_word, &info) == 0 || info.dli_fname == NULL) { return "unknown"; }
    const char* base = strrchr(info.dli_fname, '/');
    base = base != NULL ? base + 1 : info.dli_fname;
    if (strncmp(base, "libmkl", 6) == 0) { return "mkl"; }
    if (strncmp(base, "libflame", 8) == 0) { return "aocl"; }
    if (strncmp(base, "libopenblas", 11) == 0) { return "openblas"; }
    if (strncmp(base, "libarmpl", 8) == 0) { return "armpl"; }
    return "unknown";
}

/** @brief The busy-wait per call, in microseconds (BENCH_FAKE_US_<WORD>; 0 when unset). */
static long g_cost_us = 0;

/** @brief The value of `name` for the report, or "-" when unset. */
static const char* env_or_dash(const char* name) {
    const char* v = getenv(name);
    return v != NULL ? v : "-";
}

/** @brief Read the cost and append the report line at load. */
__attribute__((constructor)) static void fake_init(void) {
    const char* word = fake_word();
    char var[64];
    size_t i = 0;
    const char* prefix = "BENCH_FAKE_US_";
    for (; prefix[i] != '\0'; ++i) {
        var[i] = prefix[i];
    }
    for (const char* w = word; *w != '\0' && i + 1 < sizeof var; ++w, ++i) {
        var[i] = (*w >= 'a' && *w <= 'z') ? (char)(*w - 'a' + 'A') : *w;
    }
    var[i] = '\0';
    const char* cost = getenv(var);
    g_cost_us = cost != NULL ? strtol(cost, NULL, 10) : 0;

    const char* crash = getenv("BENCH_FAKE_CRASH");
    if (crash != NULL && strcmp(crash, word) == 0) { abort(); }

    const char* report = getenv("BENCH_FAKE_REPORT");
    if (report == NULL || *report == '\0') { return; }
    FILE* f = fopen(report, "a");
    if (f == NULL) { return; }
    fprintf(f, "%s pid=%ld OPENBLAS_NUM_THREADS=%s MKL_NUM_THREADS=%s OMP_NUM_THREADS=%s\n", word, (long)getpid(),
            env_or_dash("OPENBLAS_NUM_THREADS"), env_or_dash("MKL_NUM_THREADS"), env_or_dash("OMP_NUM_THREADS"));
    fclose(f);
}

/** @brief Spin for the configured cost: wall time, so a slow host only lengthens it. */
static void spin(void) {
    struct timespec t0;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    const long long goal = (long long)g_cost_us * 1000LL;
    do {
        clock_gettime(CLOCK_MONOTONIC, &t);
    } while (((long long)(t.tv_sec - t0.tv_sec) * 1000000000LL) + (t.tv_nsec - t0.tv_nsec) < goal);
}

/* LP64: the plain names. cblas_ddot is what the load check calls; it does not spin. */

double cblas_ddot(const int n, const double* x, const int incx, const double* y, const int incy) {
    double acc = 0.0;
    for (i64 i = 0; i < n; ++i) {
        acc += x[i * incx] * y[i * incy];
    }
    return acc;
}

void cblas_dgemm(const int order, const int ta, const int tb, const int m, const int n, const int k, const double alpha, const double* a,
                 const int lda, const double* b, const int ldb, const double beta, double* c, const int ldc) {
    (void)order, (void)ta, (void)tb, (void)m, (void)n, (void)k, (void)alpha, (void)a, (void)lda, (void)b, (void)ldb, (void)beta, (void)c,
        (void)ldc;
    spin();
}

int LAPACKE_dgetrf(int layout, int m, int n, double* a, int lda, int* ipiv) {
    (void)layout, (void)m, (void)n, (void)a, (void)lda, (void)ipiv;
    spin();
    return 0;
}

int LAPACKE_dgeqrf(int layout, int m, int n, double* a, int lda, double* tau) {
    (void)layout, (void)m, (void)n, (void)a, (void)lda, (void)tau;
    spin();
    return 0;
}

int LAPACKE_dsyevd(int layout, char jobz, char uplo, int n, double* a, int lda, double* w) {
    (void)layout, (void)jobz, (void)uplo, (void)n, (void)a, (void)lda, (void)w;
    spin();
    return 0;
}

int LAPACKE_dgesdd(int layout, char jobz, int m, int n, double* a, int lda, double* s, double* u, int ldu, double* vt, int ldvt) {
    (void)layout, (void)jobz, (void)m, (void)n, (void)a, (void)lda, (void)s, (void)u, (void)ldu, (void)vt, (void)ldvt;
    spin();
    return 0;
}

#ifdef FAKE_WITH_64
/* ILP64: MKL's `_64` names. */

double cblas_ddot_64(const i64 n, const double* x, const i64 incx, const double* y, const i64 incy) {
    double acc = 0.0;
    for (i64 i = 0; i < n; ++i) {
        acc += x[i * incx] * y[i * incy];
    }
    return acc;
}

void cblas_dgemm_64(const int order, const int ta, const int tb, const i64 m, const i64 n, const i64 k, const double alpha, const double* a,
                    const i64 lda, const double* b, const i64 ldb, const double beta, double* c, const i64 ldc) {
    (void)order, (void)ta, (void)tb, (void)m, (void)n, (void)k, (void)alpha, (void)a, (void)lda, (void)b, (void)ldb, (void)beta, (void)c,
        (void)ldc;
    spin();
}

i64 LAPACKE_dgetrf_64(int layout, i64 m, i64 n, double* a, i64 lda, i64* ipiv) {
    (void)layout, (void)m, (void)n, (void)a, (void)lda, (void)ipiv;
    spin();
    return 0;
}

i64 LAPACKE_dgeqrf_64(int layout, i64 m, i64 n, double* a, i64 lda, double* tau) {
    (void)layout, (void)m, (void)n, (void)a, (void)lda, (void)tau;
    spin();
    return 0;
}

i64 LAPACKE_dsyevd_64(int layout, char jobz, char uplo, i64 n, double* a, i64 lda, double* w) {
    (void)layout, (void)jobz, (void)uplo, (void)n, (void)a, (void)lda, (void)w;
    spin();
    return 0;
}

i64 LAPACKE_dgesdd_64(int layout, char jobz, i64 m, i64 n, double* a, i64 lda, double* s, double* u, i64 ldu, double* vt, i64 ldvt) {
    (void)layout, (void)jobz, (void)m, (void)n, (void)a, (void)lda, (void)s, (void)u, (void)ldu, (void)vt, (void)ldvt;
    spin();
    return 0;
}
#endif
/* NOLINTEND(misc-use-internal-linkage,readability-non-const-parameter,concurrency-mt-unsafe,clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling) */
