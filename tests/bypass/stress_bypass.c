/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file stress_bypass.c
 * @brief The Consumer scan under concurrency, against the real libblasius:
 *        threads Swap both dense widths between two providers already prepared, read
 *        blasius_get_bypasses, and load and unload an object so the Swaps' scans run instead of
 *        being skipped.
 *
 * The test sets LD_PRELOAD to the fake LP64 provider and opens the override
 * Consumer, so every scan finds one Bypass and names it; on macOS it opens the
 * direct Consumer, bound to the fake with no preload. Under the `tsan` preset a
 * race is a reported failure.
 *
 *   stress_bypass <bypassed consumer> <object to load and unload>
 *
 * Both providers are prepared before the threads start, so every Swap here is
 * one the scan runs on; first prepares under concurrent loads and unloads are
 * tests/capi/stress_runtime_c.c.
 */
#define _POSIX_C_SOURCE 200809L

#define BLASIUS_PREFIXED
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>

#include "blasius/blasius.h"
#include "capi_test.h"

#if !defined(SWAP_PROVIDER_A) || !defined(SWAP_PROVIDER_B)
#error "SWAP_PROVIDER_A and SWAP_PROVIDER_B must name the swap fixtures"
#endif

enum { kThreads = 8, kIterations = 300 };

static atomic_int g_failures;
static const char* g_churn;

static void fail(const char* what) {
    fprintf(stderr, "stress_bypass: %s\n", what);
    atomic_fetch_add(&g_failures, 1);
}

static blasius_provider_spec fixture(int tag, int ilp64) {
    blasius_provider_spec s = {0};
    s.path = tag == 1 ? SWAP_PROVIDER_A : SWAP_PROVIDER_B;
    s.prefix = "fx_";
    s.suffix = ilp64 ? "64_" : "";
    return s;
}

/* An LP64 Swap reports the preloaded Bypass; an ILP64 one finds none. */
static void swapper(int id, int i) {
    const int ilp64 = (i & 1) != 0;
    const blasius_provider_spec s = fixture(1 + ((id + i) & 2 ? 1 : 0), ilp64);
    const blasius_status st = blasius_set_provider(ilp64 ? BLASIUS_DENSE_ILP64 : BLASIUS_DENSE_LP64, &s);
    if (st != (ilp64 ? BLASIUS_STATUS_OK : BLASIUS_STATUS_SWAPPED_WITH_BYPASS)) { fail(blasius_status_string(st)); }
}

static void reader(void) {
    char buf[4096];
    blasius_bypass_report r;
    if (blasius_get_bypasses(BLASIUS_DENSE_LP64, &r, buf, sizeof buf, NULL) != BLASIUS_STATUS_OK || r.n_bypasses != 1 ||
        strstr(r.bypasses[0].object, "bypass_fakeprov") == NULL) {
        fail("LP64 list");
    }
    if (blasius_get_bypasses(BLASIUS_DENSE_ILP64, &r, buf, sizeof buf, NULL) != BLASIUS_STATUS_OK || r.n_bypasses != 0) {
        fail("ILP64 list");
    }
}

static void churner(void) {
    void* h = dlopen(g_churn, RTLD_NOW | RTLD_LOCAL);
    if (h == NULL) {
        fail("dlopen");
        return;
    }
    dlclose(h);
}

static void* worker(void* arg) {
    const int id = (int)(size_t)arg;
    for (int i = 0; i < kIterations; ++i) {
        switch (id % 4) {
            case 0:
            case 1: swapper(id, i); break;
            case 2: reader(); break;
            default: churner(); break;
        }
    }
    return NULL;
}

int main(int argc, char** argv) {
    capi_clean_environment();
    if (argc != 3) {
        fprintf(stderr, "usage: %s <bypassed consumer> <object to load and unload>\n", argv[0]);
        return 2;
    }
    g_churn = argv[2];
    CHECK(dlopen(argv[1], RTLD_NOW | RTLD_LOCAL) != NULL);

    // Both Slots on A, then B prepared at both widths, then back to A.
    for (int ilp64 = 0; ilp64 < 2; ++ilp64) {
        const blasius_slot slot = ilp64 ? BLASIUS_DENSE_ILP64 : BLASIUS_DENSE_LP64;
        const blasius_status want = ilp64 ? BLASIUS_STATUS_OK : BLASIUS_STATUS_SWAPPED_WITH_BYPASS;
        const blasius_provider_spec a = fixture(1, ilp64);
        const blasius_provider_spec b = fixture(2, ilp64);
        CHECK_STATUS(blasius_set_provider(slot, &a), BLASIUS_STATUS_OK); /* recorded: not resolved yet */
        void (*fn)(void) = NULL;
        CHECK_STATUS(blasius_lookup("cblas_ddot", ilp64 ? BLASIUS_WIDTH_ILP64 : BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_OK);
        CHECK_STATUS(blasius_set_provider(slot, &b), want);
        CHECK_STATUS(blasius_set_provider(slot, &a), want);
    }

    pthread_t threads[kThreads];
    for (int t = 0; t < kThreads; ++t) {
        CHECK(pthread_create(&threads[t], NULL, worker, (void*)(size_t)t) == 0);
    }
    for (int t = 0; t < kThreads; ++t) {
        CHECK(pthread_join(threads[t], NULL) == 0);
    }
    const int failures = atomic_load(&g_failures);
    if (failures != 0) {
        fprintf(stderr, "stress_bypass: %d failure(s)\n", failures);
        return 1;
    }
    printf("stress_bypass: %d threads x %d iterations, no failures\n", kThreads, kIterations);
    return 0;
}
