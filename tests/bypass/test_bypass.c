/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_bypass.c
 * @brief The read-only Consumer scan and the swapped_with_bypass status, end to
 *        end against the real libblasius:
 *
 *   test_bypass <consumer> <now|lazy> <lp64|ilp64|none> <object>
 *
 * opens the fake Consumer <consumer> (RTLD_LOCAL, bound now or lazily),
 * resolves both dense Slots to swap fixture A, then Swaps each to fixture B.
 * The Swap at the width named by the third argument must return
 * BLASIUS_STATUS_SWAPPED_WITH_BYPASS, publish all the same, and
 * blasius_get_bypasses must name <consumer> and an object whose file name is
 * <object> (one routine); every other Swap must return BLASIUS_STATUS_OK with
 * an empty list. The first-use resolution reports the same list. Last, the
 * Consumer's own standard-name calls are made, after the scan, so a lazy slot
 * binds only now: a bypassed call reaches the fake provider (42 for LP64, 64
 * for ILP64), any other reaches fixture B through BLASius (6).
 *
 * LD_PRELOAD, when the test sets it, is part of the setup.
 */
#define _POSIX_C_SOURCE 200809L

#define BLASIUS_PREFIXED
#include <dlfcn.h>

#include "blasius/blasius.h"
#include "capi_test.h"

#if !defined(SWAP_PROVIDER_A) || !defined(SWAP_PROVIDER_B)
#error "SWAP_PROVIDER_A and SWAP_PROVIDER_B must name the swap fixtures"
#endif

typedef double (*call_fn)(void);

static const double kOnes[3] = {1.0, 1.0, 1.0};

static blasius_provider_spec fixture(const char* path, int ilp64) {
    blasius_provider_spec s = {0};
    s.path = path;
    s.prefix = "fx_";
    s.suffix = ilp64 ? "64_" : "";
    return s;
}

typedef struct bypass_list {
    blasius_bypass_report r;
    void* buf;
} bypass_list;

static blasius_status get_bypasses(blasius_slot slot, bypass_list* out) {
    size_t cap = 0;
    out->buf = NULL;
    for (int attempt = 0; attempt < 16; ++attempt) {
        size_t needed = 0;
        const blasius_status st = blasius_get_bypasses(slot, &out->r, out->buf, cap, &needed);
        if (st != BLASIUS_STATUS_BUFFER_TOO_SMALL) { return st; }
        free(out->buf);
        cap = needed;
        out->buf = malloc(cap);
        if (out->buf == NULL) { return BLASIUS_STATUS_INTERNAL_ERROR; }
    }
    return BLASIUS_STATUS_BUFFER_TOO_SMALL;
}

static const char* base_name(const char* path) {
    const char* slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

/* The Slot's list says what the case expects. */
static void check_list(blasius_slot slot, int bypassed, const char* consumer, const char* object) {
    bypass_list l;
    CHECK_STATUS(get_bypasses(slot, &l), BLASIUS_STATUS_OK);
    if (!bypassed) {
        CHECK(l.r.n_bypasses == 0 && l.r.bypasses == NULL);
    } else {
        CHECK(l.r.n_bypasses == 1);
        const blasius_bypass* b = &l.r.bypasses[0];
        printf("bypass: %s -> %s (%zu routine%s)\n", b->consumer, b->object, b->routines, b->routines == 1 ? "" : "s");
        CHECK(strcmp(b->consumer, consumer) == 0);
        CHECK(strcmp(base_name(b->object), object) == 0);
        CHECK(b->routines == 1);
    }
    free(l.buf);
}

int main(int argc, char** argv) {
    capi_clean_environment();
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc != 5) {
        fprintf(stderr, "usage: %s <consumer> <now|lazy> <lp64|ilp64|none> <object>\n", argv[0]);
        return 2;
    }
    const char* consumer = argv[1];
    const int lazy = strcmp(argv[2], "lazy") == 0;
    const int bypass_lp64 = strcmp(argv[3], "lp64") == 0;
    const int bypass_ilp64 = strcmp(argv[3], "ilp64") == 0;
    const char* object = argv[4];

    // Nothing has published: there is no scan to report.
    bypass_list none;
    CHECK_STATUS(get_bypasses(BLASIUS_DENSE_LP64, &none), BLASIUS_STATUS_NO_PROVIDER);
    CHECK_STATUS(get_bypasses(BLASIUS_SPARSE_LP64, &none), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(get_bypasses(BLASIUS_DENSE_ALL, &none), BLASIUS_STATUS_BAD_VALUE);

    const blasius_provider_spec a_lp64 = fixture(SWAP_PROVIDER_A, 0);
    const blasius_provider_spec a_ilp64 = fixture(SWAP_PROVIDER_A, 1);
    const blasius_provider_spec b_lp64 = fixture(SWAP_PROVIDER_B, 0);
    const blasius_provider_spec b_ilp64 = fixture(SWAP_PROVIDER_B, 1);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a_lp64), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &a_ilp64), BLASIUS_STATUS_OK);

    void* h = dlopen(consumer, RTLD_LOCAL | (lazy ? RTLD_LAZY : RTLD_NOW));
    if (h == NULL) {
        fprintf(stderr, "dlopen %s: %s\n", consumer, dlerror());
        return 1;
    }

    // First use: both Slots resolve to A, and the scan runs there too.
    blasius_slot_status loaded[4];
    size_t n_loaded = 0;
    CHECK_STATUS(blasius_load_all(loaded, 4, &n_loaded), BLASIUS_STATUS_OK);
    CHECK(blasius_cblas_ddot(3, kOnes, 1, kOnes, 1) == 3.0);
    CHECK(blasius_cblas_ddot_64(3, kOnes, 1, kOnes, 1) == 3.0);
    check_list(BLASIUS_DENSE_LP64, bypass_lp64, consumer, object);
    check_list(BLASIUS_DENSE_ILP64, bypass_ilp64, consumer, object);

    // The Swaps: each publishes, and reports a Bypass at its own width only.
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &b_lp64), bypass_lp64 ? BLASIUS_STATUS_SWAPPED_WITH_BYPASS : BLASIUS_STATUS_OK);
    CHECK(blasius_cblas_ddot(3, kOnes, 1, kOnes, 1) == 6.0);
    check_list(BLASIUS_DENSE_LP64, bypass_lp64, consumer, object);

    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &b_ilp64),
                 bypass_ilp64 ? BLASIUS_STATUS_SWAPPED_WITH_BYPASS : BLASIUS_STATUS_OK);
    CHECK(blasius_cblas_ddot_64(3, kOnes, 1, kOnes, 1) == 6.0);
    check_list(BLASIUS_DENSE_ILP64, bypass_ilp64, consumer, object);

    // A Swap the slot info counts like any other.
    char buf[2048];
    blasius_slot_info info;
    CHECK_STATUS(blasius_get_slot_info(BLASIUS_DENSE_LP64, &info, buf, sizeof buf, NULL), BLASIUS_STATUS_OK);
    CHECK(info.swap_count == 2 && info.last_failure_status == BLASIUS_STATUS_OK);

    // What the Consumer's own calls reach, bound only now in the lazy case.
    const call_fn prefixed = (call_fn)dlsym(h, "consumer_prefixed_ddot");
    CHECK(prefixed != NULL && prefixed() == 6.0);
    const call_fn lp64 = (call_fn)dlsym(h, "consumer_ddot");
    if (lp64 != NULL) {
        const double got = lp64();
        printf("consumer_ddot: %g\n", got);
        CHECK(got == (bypass_lp64 ? 42.0 : 6.0));
    }
    const call_fn ilp64 = (call_fn)dlsym(h, "consumer_ddot64");
    if (ilp64 != NULL) {
        const double got = ilp64();
        printf("consumer_ddot64: %g\n", got);
        CHECK(got == (bypass_ilp64 ? 64.0 : 6.0));
    }
    printf("ok\n");
    return 0;
}
