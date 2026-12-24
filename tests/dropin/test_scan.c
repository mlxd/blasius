/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_scan.c
 * @brief blasius_scan_bypasses(): which loaded modules call another BLAS, for modules that don't
 *        depend on BLASius (wheel_module.c, module_blas.c).
 *
 * The same module loaded before and after the drop-in libraries is what a too-late import does: the
 * first copy is reported, at both widths, and the second is not. A `scipy_` name BLASius lacks is
 * reported although the module's other call is served, and a module with plain names is. The
 * libraries that serve those calls are not reported for the calls they make themselves. What a Swap
 * returns is left alone.
 */
#define _DEFAULT_SOURCE /* setenv() in capi_test.h */

#include <dlfcn.h>

#include "blasius/blasius_runtime.h"
#include "capi_test.h"

/** @brief One expected Bypass. */
typedef struct expected {
    const char* consumer;
    const char* object;
} expected;

/** @brief Check that the scan of @p slot finds one routine of each of @p want, in any order, and nothing else. */
static void check_scan(blasius_slot slot, const expected* want, size_t n) {
    char buf[16384];
    blasius_bypass_report r;
    size_t needed = 0;
    CHECK_STATUS(blasius_scan_bypasses(slot, &r, buf, sizeof buf, &needed), BLASIUS_STATUS_OK);
    for (size_t i = 0; i < r.n_bypasses; ++i) {
        printf("bypass: %s -> %s (%zu)\n", r.bypasses[i].consumer, r.bypasses[i].object, r.bypasses[i].routines);
    }
    printf("--\n");
    CHECK(r.n_bypasses == n);
    for (size_t k = 0; k < n; ++k) {
        size_t hits = 0;
        for (size_t i = 0; i < r.n_bypasses; ++i) {
            const blasius_bypass* b = &r.bypasses[i];
            if (strcmp(b->consumer, want[k].consumer) == 0 && strcmp(b->object, want[k].object) == 0 && b->routines == 1) { ++hits; }
        }
        CHECK(hits == 1);
    }
    if (n > 0) {
        CHECK_STATUS(blasius_scan_bypasses(slot, &r, buf, needed - 1, NULL), BLASIUS_STATUS_BUFFER_TOO_SMALL);
        CHECK(r.n_bypasses == 0 && r.bypasses == NULL);
    }
}

/** @brief Load a module the way Python does. */
static void* load(const char* path) {
    void* h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (h == NULL) { fprintf(stderr, "%s\n", dlerror()); }
    CHECK(h != NULL);
    return h;
}

int main(void) {
    capi_clean_environment();
    blasius_bypass_report r;
    CHECK_STATUS(blasius_scan_bypasses(BLASIUS_SPARSE_LP64, &r, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_scan_bypasses(BLASIUS_DENSE_ALL, &r, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_scan_bypasses(BLASIUS_DENSE_LP64, NULL, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);
    check_scan(BLASIUS_DENSE_LP64, NULL, 0);

    load(MODULE_EARLY);
    CHECK(dlopen(DROPIN_ILP64, RTLD_NOW | RTLD_GLOBAL) != NULL);
    CHECK(dlopen(DROPIN_LP64, RTLD_NOW | RTLD_GLOBAL) != NULL);
    load(MODULE_LATE);
    const expected early[] = {
        {MODULE_EARLY, BLAS_WHEEL}
    };
    check_scan(BLASIUS_DENSE_LP64, early, 1);
    check_scan(BLASIUS_DENSE_ILP64, early, 1);

    load(MODULE_NEW);
    void* plain = load(MODULE_PLAIN);
    const expected all[] = {
        {MODULE_EARLY, BLAS_WHEEL },
        {MODULE_NEW,   BLAS_WHEEL },
        {MODULE_PLAIN, BLAS_PLAIN },
        {MODULE_PLAIN, BLAS_CPLAIN}
    };
    check_scan(BLASIUS_DENSE_LP64, all, 4);
    check_scan(BLASIUS_DENSE_ILP64, early, 1);

    /* Each call looks again. */
    CHECK(dlclose(plain) == 0);
    check_scan(BLASIUS_DENSE_LP64, all, 2);

    /* Scanning opened no provider, and a Swap still judges only what depends on BLASius. */
    char buf[4096];
    CHECK_STATUS(blasius_get_bypasses(BLASIUS_DENSE_LP64, &r, buf, sizeof buf, NULL), BLASIUS_STATUS_NO_PROVIDER);
    blasius_provider_spec spec = {0};
    spec.path = PROVIDER;
    spec.prefix = "fxn_";
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &spec), BLASIUS_STATUS_OK);
    void (*fn)(void) = NULL;
    CHECK_STATUS(blasius_lookup("cblas_ddot", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_OK); /* first use: publishes */
    CHECK_STATUS(blasius_get_bypasses(BLASIUS_DENSE_LP64, &r, buf, sizeof buf, NULL), BLASIUS_STATUS_OK);
    CHECK(r.n_bypasses == 0);
    check_scan(BLASIUS_DENSE_LP64, all, 2);
    printf("ok\n");
    return 0;
}
