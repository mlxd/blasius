/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file stress_config_c.c
 * @brief Thread-safety stress of the configuration C ABI: many threads call
 *        blasius_set_*, blasius_default_*, blasius_explain and blasius_set_provider Swaps
 *        concurrently with no external lock, while others call through the Slots being swapped.
 *
 * Built in every preset; under the `tsan` preset a race is a reported failure
 * (TSAN_OPTIONS=halt_on_error=1).
 *
 * C11 with pthreads, no C++ in the translation unit, against the real
 * libblasius and the Swap fixtures (prefix fx_, cblas_ddot = tag * dot).
 */
#define _POSIX_C_SOURCE 200809L

#define BLASIUS_PREFIXED
#include <pthread.h>
#include <stdatomic.h>

#include "blasius/blasius.h"
#include "blasius_private.h"
#include "capi_test.h"

#ifndef SWAP_PROVIDER_A
#error "SWAP_PROVIDER_A / SWAP_PROVIDER_B must name the Swap fixture libraries"
#endif

enum { kThreads = 12, kIterations = 1000 };

static atomic_int g_failures;

static void fail(const char* what, blasius_status st) {
    fprintf(stderr, "stress: %s returned %s\n", what, blasius_status_string(st));
    atomic_fetch_add(&g_failures, 1);
}

/* `st` must be one of the listed statuses. */
static void expect(const char* what, blasius_status st, blasius_status a, blasius_status b) {
    if (st != a && st != b) { fail(what, st); }
}

static blasius_provider_spec fixture(int tag, int ilp64) {
    blasius_provider_spec s = {0};
    s.path = tag == 1 ? SWAP_PROVIDER_A : SWAP_PROVIDER_B;
    s.prefix = "fx_";
    s.suffix = ilp64 ? "64_" : "";
    return s;
}

static const double kOnes[3] = {1.0, 1.0, 1.0};

/* Swaps both widths back and forth. */
static void swapper(int id, int i) {
    const int tag = 1 + ((id + i) & 1);
    const blasius_slot slot = (i & 2) ? BLASIUS_DENSE_ILP64 : BLASIUS_DENSE_LP64;
    const blasius_provider_spec s = fixture(tag, slot == BLASIUS_DENSE_ILP64);
    expect("set_provider (Swap)", blasius_set_provider(slot, &s), BLASIUS_STATUS_OK, BLASIUS_STATUS_OK);
    /* A Consumer default after resolution never Swaps. */
    expect("default_provider", blasius_default_provider(slot, &s), BLASIUS_STATUS_ALREADY_RESOLVED, BLASIUS_STATUS_ALREADY_RESOLVED);
}

/* Calls through the Slots that are being swapped. */
static void caller(void) {
    const double lp = blasius_cblas_ddot(3, kOnes, 1, kOnes, 1);
    const double ilp = blasius_cblas_ddot_64(3, kOnes, 1, kOnes, 1);
    if ((lp != 3.0 && lp != 6.0) || (ilp != 3.0 && ilp != 6.0)) {
        fprintf(stderr, "stress: a call reached neither fixture (%g, %g)\n", lp, ilp);
        atomic_fetch_add(&g_failures, 1);
    }
}

/* Requests on every other field, in both tiers. */
static void requester(int id, int i) {
    const int v = (id + i) % 4;
    expect("set_threads", blasius_set_threads(1 + v), BLASIUS_STATUS_OK, BLASIUS_STATUS_OK);
    expect("default_threads", blasius_default_threads(1 + v), BLASIUS_STATUS_ALREADY_RESOLVED, BLASIUS_STATUS_ALREADY_RESOLVED);
    expect("set_nancheck", blasius_set_nancheck(v & 1 ? BLASIUS_NANCHECK_OFF : BLASIUS_NANCHECK_ON), BLASIUS_STATUS_OK, BLASIUS_STATUS_OK);
    expect("default_row_major", blasius_default_row_major(BLASIUS_ROW_MAJOR_FAST), BLASIUS_STATUS_ALREADY_RESOLVED,
           BLASIUS_STATUS_ALREADY_RESOLVED);
    expect("set_row_major", blasius_set_row_major(v & 1 ? BLASIUS_ROW_MAJOR_FAST : BLASIUS_ROW_MAJOR_EXACT), BLASIUS_STATUS_OK,
           BLASIUS_STATUS_OK);
    expect("set_log", blasius_set_log(v & 1 ? "warning" : "error"), BLASIUS_STATUS_OK, BLASIUS_STATUS_OK);
    expect("set_preload", blasius_set_preload((unsigned)v & 3u), BLASIUS_STATUS_OK, BLASIUS_STATUS_OK);
    expect("set_load", blasius_set_load(BLASIUS_LOAD_LAZY), BLASIUS_STATUS_OK, BLASIUS_STATUS_OK);
    expect("set_on_missing", blasius_set_on_missing(BLASIUS_ON_MISSING_BASELINE), BLASIUS_STATUS_OK, BLASIUS_STATUS_OK);
    expect("set_sparse_on_missing",
           blasius_set_sparse_on_missing(v & 1 ? BLASIUS_SPARSE_ON_MISSING_STATUS : BLASIUS_SPARSE_ON_MISSING_BASELINE), BLASIUS_STATUS_OK,
           BLASIUS_STATUS_OK);
    expect("set_fortran_unserved", blasius_set_fortran_unserved(v & 1 ? BLASIUS_FORTRAN_UNSERVED_ABORT : BLASIUS_FORTRAN_UNSERVED_INFO),
           BLASIUS_STATUS_OK, BLASIUS_STATUS_OK);
    const char* order[] = {v & 1 ? "mkl" : "aocl", "openblas"};
    expect("set_auto_order", blasius_set_auto_order(BLASIUS_DENSE_ALL, order, 2), BLASIUS_STATUS_OK, BLASIUS_STATUS_OK);
    expect("default_auto_order", blasius_default_auto_order(BLASIUS_SPARSE_LP64, order, 1), BLASIUS_STATUS_OK, BLASIUS_STATUS_SHADOWED);
    const blasius_provider_spec b = fixture(2, id & 1);
    expect("set_baseline", blasius_set_baseline(id & 1 ? BLASIUS_DENSE_ILP64 : BLASIUS_DENSE_LP64, &b), BLASIUS_STATUS_OK,
           BLASIUS_STATUS_OK);
    expect("set_config_text", blasius_set_config_text("threads = 3\n"), BLASIUS_STATUS_ALREADY_RESOLVED, BLASIUS_STATUS_ALREADY_RESOLVED);
    /* Attribution is per thread: set it, then use it at once. */
    blasius_private_attribute_next("stress", "stress.py");
    expect("default_log", blasius_default_log("info"), BLASIUS_STATUS_ALREADY_RESOLVED, BLASIUS_STATUS_ALREADY_RESOLVED);
}

/* Reads every field of every Slot. */
static void explainer(void) {
    const blasius_slot slots[] = {BLASIUS_DENSE_LP64, BLASIUS_DENSE_ILP64, BLASIUS_SPARSE_LP64, BLASIUS_SPARSE_ILP64};
    for (int f = BLASIUS_FIELD_PROVIDER; f <= BLASIUS_FIELD_FORTRAN_UNSERVED; ++f) {
        for (size_t s = 0; s < sizeof slots / sizeof slots[0]; ++s) {
            capi_explained e;
            const blasius_status st = capi_explain((blasius_field)f, slots[s], &e);
            if (st != BLASIUS_STATUS_OK || e.p.value == NULL) { fail("explain", st); }
            capi_release(&e);
            if (f > BLASIUS_FIELD_AUTO_ORDER) { break; }
        }
    }
}

static void* worker(void* arg) {
    const int id = (int)(size_t)arg;
    for (int i = 0; i < kIterations; ++i) {
        switch (id % 4) {
            case 0: swapper(id, i); break;
            case 1: caller(); break;
            case 2: requester(id, i); break;
            default: explainer(); break;
        }
    }
    return NULL;
}

int main(void) {
    capi_clean_environment();
    /* Both dense Slots resolve to fixture A, so every later provider request is a Swap. */
    const blasius_provider_spec a = fixture(1, 0);
    const blasius_provider_spec a64 = fixture(1, 1);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &a64), BLASIUS_STATUS_OK);
    CHECK(blasius_cblas_ddot(3, kOnes, 1, kOnes, 1) == 3.0);
    CHECK(blasius_cblas_ddot_64(3, kOnes, 1, kOnes, 1) == 3.0);

    pthread_t threads[kThreads];
    for (int t = 0; t < kThreads; ++t) {
        CHECK(pthread_create(&threads[t], NULL, worker, (void*)(size_t)t) == 0);
    }
    for (int t = 0; t < kThreads; ++t) {
        CHECK(pthread_join(threads[t], NULL) == 0);
    }

    const int failures = atomic_load(&g_failures);
    if (failures != 0) {
        fprintf(stderr, "stress: %d failure(s)\n", failures);
        return 1;
    }
    printf("stress: %d threads x %d iterations, no failures\n", kThreads, kIterations);
    return 0;
}
