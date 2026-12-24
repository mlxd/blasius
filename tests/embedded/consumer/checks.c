/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file checks.c
 * @brief The embedded Shipped baseline as a Consumer sees it.
 *
 * embedded_checks("first", NULL): with nothing configured, the first LP64
 * dgemm runs on the embedded LP64 baseline and the first ILP64 dgemm on the
 * ILP64 one; introspection reports static link; ddot and dgesv are correct at
 * both widths (dgesv's pivots prove the width of the code that ran).
 *
 * embedded_checks("gap", NULL): the environment makes a fake provider Active
 * at both widths; its Gaps (dscal, dgesv) are served by the embedded baseline
 * of the same width, which lives in the module that holds libblasius.
 *
 * Prints `module <path>` for every loaded module, other than libblasius,
 * whose name mentions a BLAS, and `threads-at-load <n>`, the process's thread
 * count before its first BLAS call (Linux).
 */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#include <blasius/blasius.h>
#include <blasius/blasius_runtime.h>

#if defined(__linux__)
#include <link.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#define ROW_MAJOR 101
#define COL_MAJOR 102
#define NO_TRANS  111

static int failures = 0;

#define CHECK(cond, ...)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            fprintf(stderr, "FAILED %s:%d: %s: ", __FILE__, __LINE__, #cond); \
            fprintf(stderr, __VA_ARGS__);                                     \
            fprintf(stderr, "\n");                                            \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

static void print_module(const char* path) {
    /* The file name only: a directory such as a checkout called `blasius` says nothing. */
    const char* slash = strrchr(path, '/');
    const char* name = slash != NULL ? slash + 1 : path;
    const int blas = strstr(name, "blas") != NULL || strstr(name, "mkl") != NULL;
    if (blas && strncmp(name, "libblasius.", 11) != 0) { printf("module %s\n", path); }
}

#if defined(__linux__)
static int print_loaded(struct dl_phdr_info* info, size_t size, void* data) {
    (void)size;
    (void)data;
    print_module(info->dlpi_name);
    return 0;
}

static int thread_count(void) {
    FILE* f = fopen("/proc/self/status", "r");
    char line[256];
    int n = -1;
    if (f == NULL) { return -1; }
    while (fgets(line, sizeof line, f) != NULL) {
        if (sscanf(line, "Threads: %d", &n) == 1) { break; }
    }
    fclose(f);
    return n;
}
#endif

/* The Slot's Active provider: its name and Binding mode. */
static void check_slot(blasius_slot slot, const char* name, blasius_binding binding, const char* prefix) {
    blasius_slot_info info;
    char buf[4096];
    size_t needed = 0;
    const blasius_status st = blasius_get_slot_info(slot, &info, buf, sizeof buf, &needed);
    CHECK(st == BLASIUS_STATUS_OK, "slot %d: status %d", (int)slot, (int)st);
    if (st != BLASIUS_STATUS_OK) { return; }
    CHECK(info.active, "slot %d not active", (int)slot);
    if (name != NULL) {
        CHECK(info.provider_name != NULL && strcmp(info.provider_name, name) == 0, "slot %d provider '%s', expected '%s'", (int)slot,
              info.provider_name ? info.provider_name : "(null)", name);
    }
    CHECK(info.binding == binding, "slot %d binding %d, expected %d", (int)slot, (int)info.binding, (int)binding);
    if (prefix != NULL) {
        CHECK(info.prefix != NULL && strcmp(info.prefix, prefix) == 0, "slot %d prefix '%s', expected '%s'", (int)slot,
              info.prefix ? info.prefix : "(null)", prefix);
    }
    printf("slot %d: %s (%s) binding %d\n", (int)slot, info.provider_name ? info.provider_name : "(null)",
           info.library_path ? info.library_path : "(null)", (int)info.binding);
}

/* A Gap at `width` is served by the embedded baseline: the module that holds
 * libblasius, whichever that is (libblasius.so, or the static Consumer). */
static void check_gap_route(const char* routine, blasius_width width, const char* module) {
    blasius_routine_route r;
    char buf[4096];
    size_t needed = 0;
    const blasius_status st = blasius_get_route(routine, width, &r, buf, sizeof buf, &needed);
    CHECK(st == BLASIUS_STATUS_OK, "%s route status %d", routine, (int)st);
    if (st != BLASIUS_STATUS_OK) { return; }
    CHECK(r.route == BLASIUS_ROUTE_GAP_BASELINE, "%s (width %d) route %d, expected gap->baseline", routine, (int)width, (int)r.route);
    CHECK(r.provider != NULL && strcmp(r.provider, module) == 0, "%s (width %d) served by '%s', expected '%s'", routine, (int)width,
          r.provider ? r.provider : "(null)", module);
}

static void check_dgemm(void) {
    const double a[4] = {1, 3, 2, 4}; /* [[1,2],[3,4]], column-major */
    const double b[4] = {5, 7, 6, 8}; /* [[5,6],[7,8]] */
    double c[4] = {0, 0, 0, 0};
    blasius_cblas_dgemm(COL_MAJOR, NO_TRANS, NO_TRANS, 2, 2, 2, 1.0, a, 2, b, 2, 0.0, c, 2);
    CHECK(c[0] == 19 && c[1] == 43 && c[2] == 22 && c[3] == 50, "LP64 dgemm gave %g %g %g %g", c[0], c[1], c[2], c[3]);
    check_slot(BLASIUS_DENSE_LP64, "shipped-baseline", BLASIUS_BINDING_STATIC_LINK, "blasius_lp64_");
    memset(c, 0, sizeof c);
    blasius_cblas_dgemm_64(COL_MAJOR, NO_TRANS, NO_TRANS, 2, 2, 2, 1.0, a, 2, b, 2, 0.0, c, 2);
    CHECK(c[0] == 19 && c[1] == 43 && c[2] == 22 && c[3] == 50, "ILP64 dgemm gave %g %g %g %g", c[0], c[1], c[2], c[3]);
    check_slot(BLASIUS_DENSE_ILP64, "shipped-baseline", BLASIUS_BINDING_STATIC_LINK, "blasius_ilp64_");
}

static void check_ddot(void) {
    const double x[3] = {1, 2, 3};
    const double y[3] = {4, 5, 6};
    const double d = blasius_cblas_ddot(3, x, 1, y, 1);
    const double d64 = blasius_cblas_ddot_64(3, x, 1, y, 1);
    CHECK(d == 32, "LP64 ddot gave %g", d);
    CHECK(d64 == 32, "ILP64 ddot gave %g", d64);
}

/* [[1,2],[3,4]] x = [5,11] gives x = [1,2], with pivots [2,2]. LP64 code
 * writes 32-bit pivots and ILP64 code 64-bit ones, so the pivots show which
 * width's code ran. */
static void check_dgesv(void) {
    double a[4] = {1, 2, 3, 4};
    double b[2] = {5, 11};
    blasius_int ipiv[4] = {-1, -1, -1, -1};
    const blasius_int info = blasius_LAPACKE_dgesv(ROW_MAJOR, 2, 1, a, 2, ipiv, b, 1);
    CHECK(info == 0 && b[0] == 1 && b[1] == 2, "LP64 dgesv gave info %d, x %g %g", (int)info, b[0], b[1]);
    CHECK(ipiv[0] == 2 && ipiv[1] == 2 && ipiv[2] == -1 && ipiv[3] == -1, "LP64 dgesv pivots %d %d %d %d", (int)ipiv[0], (int)ipiv[1],
          (int)ipiv[2], (int)ipiv[3]);

    double a64[4] = {1, 2, 3, 4};
    double b64[2] = {5, 11};
    blasius_int64 ipiv64[2] = {-1, -1};
    const blasius_int64 info64 = blasius_LAPACKE_dgesv_64(ROW_MAJOR, 2, 1, a64, 2, ipiv64, b64, 1);
    CHECK(info64 == 0 && b64[0] == 1 && b64[1] == 2, "ILP64 dgesv gave info %lld, x %g %g", (long long)info64, b64[0], b64[1]);
    CHECK(ipiv64[0] == 2 && ipiv64[1] == 2, "ILP64 dgesv pivots %lld %lld", (long long)ipiv64[0], (long long)ipiv64[1]);
}

static void check_dscal(void) {
    double x[3] = {1, 2, 3};
    blasius_cblas_dscal(3, 2.0, x, 1);
    CHECK(x[0] == 2 && x[1] == 4 && x[2] == 6, "LP64 dscal gave %g %g %g", x[0], x[1], x[2]);
    double x64[3] = {1, 2, 3};
    blasius_cblas_dscal_64(3, 2.0, x64, 1);
    CHECK(x64[0] == 2 && x64[1] == 4 && x64[2] == 6, "ILP64 dscal gave %g %g %g", x64[0], x64[1], x64[2]);
}

/* A routine the baseline lacks has an empty table entry, not an address. */
static void check_unserved(void) {
    for (int w = 0; w < 2; ++w) {
        blasius_routine_route r;
        char buf[4096];
        size_t needed = 0;
        const blasius_status st = blasius_get_route("LAPACKE_dgesvxx", (blasius_width)w, &r, buf, sizeof buf, &needed);
        CHECK(st == BLASIUS_STATUS_OK && r.route == BLASIUS_ROUTE_UNSERVED, "LAPACKE_dgesvxx (width %d) status %d route %d", w, (int)st,
              (int)r.route);
    }
}

int embedded_checks(const char* mode) {
#if defined(__linux__)
    printf("threads-at-load %d\n", thread_count());
#endif
    if (mode != NULL && strcmp(mode, "gap") == 0) {
        /* The module libblasius's code is in, which holds the embedded baseline. */
        Dl_info self;
        if (dladdr((const void*)&blasius_cblas_ddot, &self) == 0 || self.dli_fname == NULL) {
            fprintf(stderr, "dladdr failed\n");
            return 1;
        }
        check_ddot(); /* served by the fake provider, which resolves both Slots */
        check_slot(BLASIUS_DENSE_LP64, NULL, BLASIUS_BINDING_RUNTIME_LOAD, "fxa_");
        check_slot(BLASIUS_DENSE_ILP64, NULL, BLASIUS_BINDING_RUNTIME_LOAD, "fxa_");
        for (int w = 0; w < 2; ++w) {
            check_gap_route("cblas_dscal", (blasius_width)w, self.dli_fname);
            check_gap_route("LAPACKE_dgesv", (blasius_width)w, self.dli_fname);
        }
        check_dscal();
        check_dgesv();
    } else {
        check_dgemm();
        check_ddot();
        check_dgesv();
        check_unserved();
    }
#if defined(__linux__)
    dl_iterate_phdr(print_loaded, NULL);
#elif defined(__APPLE__)
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        print_module(_dyld_get_image_name(i));
    }
#endif
    if (failures == 0) { printf("embedded: ok\n"); }
    return failures == 0 ? 0 : 1;
}
