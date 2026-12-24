/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file stress_runtime_c.c
 * @brief Thread-safety stress of the run-time C ABI: threads call
 *        blasius_get_slot_info, the three lookups (calling what they return), blasius_get_coverage,
 *        blasius_get_route, blasius_get_bypasses, blasius_load_all and blasius_set_num_threads,
 *        with no external lock, while others Swap both dense widths and call through them, and one
 *        more thread loads and unloads an unrelated library the whole time.
 *
 * The Consumer scan under concurrent loads and unloads is
 * tests/bypass/stress_bypass.c. Built in every preset; under the `tsan` preset
 * a race is a reported failure (TSAN_OPTIONS=halt_on_error=1).
 *
 * C11 with pthreads, no C++ in the translation unit, against the real
 * libblasius and the Swap fixtures (prefix fx_, cblas_ddot = tag * dot), with
 * the Gap fixture's baseline role (prefix fxb_) as both Baseline providers.
 */
#define _POSIX_C_SOURCE 200809L

#define BLASIUS_PREFIXED
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

#include "blasius/blasius.h"
#include "capi_test.h"

#if !defined(SWAP_PROVIDER_A) || !defined(GAP_BASELINE_LIB) || !defined(COVERAGE_PROVIDER)
#error "SWAP_PROVIDER_A/_B, GAP_BASELINE_LIB and COVERAGE_PROVIDER must name the fixture libraries"
#endif

enum { kThreads = 12, kIterations = 400, kCoverageIterations = 20 };

typedef double (*ddot_fn)(int, const double*, int, const double*, int);
typedef double (*ddot64_fn)(long long, const double*, long long, const double*, long long);
typedef int (*int_fn)(void);

static atomic_int g_failures;
static atomic_int g_done;
static const double kOnes[3] = {1.0, 1.0, 1.0};

static void fail(const char* what, blasius_status st) {
    fprintf(stderr, "stress: %s returned %s\n", what, blasius_status_string(st));
    atomic_fetch_add(&g_failures, 1);
}

static void expect(const char* what, blasius_status st, blasius_status want) {
    if (st != want) { fail(what, st); }
}

static void check(const char* what, int ok) {
    if (!ok) {
        fprintf(stderr, "stress: %s\n", what);
        atomic_fetch_add(&g_failures, 1);
    }
}

static blasius_provider_spec fixture(int tag, int ilp64) {
    blasius_provider_spec s = {0};
    s.path = tag == 1 ? SWAP_PROVIDER_A : SWAP_PROVIDER_B;
    s.prefix = "fx_";
    s.suffix = ilp64 ? "64_" : "";
    return s;
}

static blasius_provider_spec baseline(int ilp64) {
    blasius_provider_spec s = {0};
    s.path = GAP_BASELINE_LIB;
    s.prefix = "fxb_";
    s.suffix = ilp64 ? "64_" : "";
    return s;
}

static int is_tag(double r) { return r == 3.0 || r == 6.0; }

/* Swaps both widths back and forth; sometimes fails one. */
static void swapper(int id, int i) {
    const blasius_slot slot = (i & 2) ? BLASIUS_DENSE_ILP64 : BLASIUS_DENSE_LP64;
    const int ilp64 = slot == BLASIUS_DENSE_ILP64;
    if (i % 25 == 7) {
        blasius_provider_spec missing = fixture(1, ilp64);
        missing.path = "/nonexistent/libblasius_no_such_provider.so";
        expect("set_provider (failing Swap)", blasius_set_provider(slot, &missing), BLASIUS_STATUS_LIBRARY_NOT_FOUND);
        return;
    }
    const blasius_provider_spec s = fixture(1 + ((id + i) & 1), ilp64);
    expect("set_provider (Swap)", blasius_set_provider(slot, &s), BLASIUS_STATUS_OK);
}

/* Calls through the Slots being swapped. */
static void caller(void) {
    check("a call reached neither fixture", is_tag(blasius_cblas_ddot(3, kOnes, 1, kOnes, 1)));
    check("an ILP64 call reached neither fixture", is_tag(blasius_cblas_ddot_64(3, kOnes, 1, kOnes, 1)));
}

/* Reports every Slot. */
static void introspector(void) {
    const blasius_slot slots[] = {BLASIUS_DENSE_LP64, BLASIUS_DENSE_ILP64, BLASIUS_SPARSE_LP64, BLASIUS_SPARSE_ILP64};
    char buf[2048];
    for (size_t s = 0; s < 4; ++s) {
        blasius_slot_info info;
        const blasius_status st = blasius_get_slot_info(slots[s], &info, buf, sizeof buf, NULL);
        expect("get_slot_info", st, BLASIUS_STATUS_OK);
        if (st == BLASIUS_STATUS_OK && s < 2) {
            check("a dense Slot lost its provider", info.active == 1 && info.library_path != NULL && info.swap_count >= 1);
        }
    }
    /* No Consumer here binds a standard name elsewhere. */
    for (size_t s = 0; s < 2; ++s) {
        blasius_bypass_report r;
        expect("get_bypasses", blasius_get_bypasses(slots[s], &r, buf, sizeof buf, NULL), BLASIUS_STATUS_OK);
        check("a Bypass where there is none", r.n_bypasses == 0);
    }
}

/* The three lookups, calling what they return. */
static void looker(int id, int i) {
    void (*fn)(void) = NULL;
    blasius_status st = blasius_lookup("cblas_ddot", BLASIUS_WIDTH_LP64, &fn);
    expect("lookup", st, BLASIUS_STATUS_OK);
    if (st == BLASIUS_STATUS_OK) { check("a spec lookup reached neither fixture", is_tag(((ddot_fn)fn)(3, kOnes, 1, kOnes, 1))); }
    st = blasius_lookup("cblas_ddot", BLASIUS_WIDTH_ILP64, &fn);
    expect("lookup ILP64", st, BLASIUS_STATUS_OK);
    if (st == BLASIUS_STATUS_OK) { check("an ILP64 spec lookup reached neither fixture", is_tag(((ddot64_fn)fn)(3, kOnes, 1, kOnes, 1))); }

    st = blasius_lookup_raw("openblas_get_num_threads", BLASIUS_WIDTH_LP64, &fn);
    expect("lookup_raw", st, BLASIUS_STATUS_OK);
    if (st == BLASIUS_STATUS_OK) {
        const int v = ((int_fn)fn)();
        check("a raw lookup reached neither fixture", v == 1001 || v == 1002);
    }
    expect("lookup_raw (missing)", blasius_lookup_raw("blasius_no_such_symbol_anywhere", BLASIUS_WIDTH_ILP64, &fn),
           BLASIUS_STATUS_SYMBOL_NOT_FOUND);

    const int tag = 1 + ((id + i) & 1);
    const int ilp64 = i & 1;
    const blasius_provider_spec named = fixture(tag, ilp64);
    st = blasius_lookup_named(&named, ilp64 ? BLASIUS_WIDTH_ILP64 : BLASIUS_WIDTH_LP64, "cblas_ddot", &fn);
    expect("lookup_named", st, BLASIUS_STATUS_OK);
    if (st == BLASIUS_STATUS_OK) {
        const double r = ilp64 ? ((ddot64_fn)fn)(3, kOnes, 1, kOnes, 1) : ((ddot_fn)fn)(3, kOnes, 1, kOnes, 1);
        check("a named lookup reached the wrong provider", r == 3.0 * tag);
    }
}

/* Coverage and route queries, which wait for Swaps on their width. */
static void coverer(int i) {
    enum { kCap = 512 * 1024 }; /* every routine a Gap needs about 130 KB */
    char* buf = malloc(kCap);
    if (buf == NULL) {
        fail("malloc", BLASIUS_STATUS_INTERNAL_ERROR);
        return;
    }
    const blasius_slot slot = (i & 1) ? BLASIUS_DENSE_ILP64 : BLASIUS_DENSE_LP64;
    blasius_coverage c;
    size_t needed = 0;
    const blasius_status st = blasius_get_coverage(slot, &c, buf, kCap, &needed);
    expect("get_coverage", st, BLASIUS_STATUS_OK);
    if (st == BLASIUS_STATUS_OK) {
        check("coverage counts disagree", c.native_count + c.adapter_count + c.n_gaps == c.routine_count && c.native_count >= 3);
    }
    free(buf);
    blasius_routine_route r;
    char rbuf[1024];
    expect("get_route", blasius_get_route("cblas_drotmg", (i & 1) ? BLASIUS_WIDTH_ILP64 : BLASIUS_WIDTH_LP64, &r, rbuf, sizeof rbuf, NULL),
           BLASIUS_STATUS_OK);
    check("cblas_drotmg is not a Gap to the Baseline provider", r.route == BLASIUS_ROUTE_GAP_BASELINE);
}

/* The eager load and the thread endpoint, against the same Slots. */
static void loader(int i) {
    blasius_slot_status st[4];
    size_t n = 0;
    expect("load_all", blasius_load_all(st, 4, &n), BLASIUS_STATUS_OK);
    check("load_all reported the wrong Slots", n == 2 && st[0].slot == BLASIUS_DENSE_LP64 && st[1].slot == BLASIUS_DENSE_ILP64);
    expect("set_num_threads", blasius_set_num_threads(1 + (i % 4)), BLASIUS_STATUS_OK);
    check("get_num_threads", blasius_get_num_threads() >= 1);
}

static void* worker(void* arg) {
    const int id = (int)(size_t)arg;
    const int iterations = id % 6 == 4 ? kCoverageIterations : kIterations;
    for (int i = 0; i < iterations; ++i) {
        switch (id % 6) {
            case 0: swapper(id, i); break;
            case 1: caller(); break;
            case 2: introspector(); break;
            case 3: looker(id, i); break;
            case 4: coverer(i); break;
            default: loader(i); break;
        }
    }
    return NULL;
}

/*
 * A Consumer's own loads and unloads, unrelated to BLASius, while the Swaps
 * run: each Swap's first prepare reads the loader's object list, which this
 * thread changes.
 *
 * It pauses between rounds. dlopen and dlclose hold glibc's loader lock for
 * their whole run, and every dlsym takes the same lock. That lock is not fair:
 * a thread that unlocks and locks again at once wins over a waiter the unlock
 * only just woke. With no pause this thread holds the lock almost all the
 * time, and a coverage query (thousands of dlsyms, under its Slot's lock) can
 * wait for minutes, while every other worker waits for that Slot and this loop
 * stops only once they are all done. The pause is longer than a wake-up, so a
 * waiting dlsym gets the lock at least once each round, and the loads and
 * unloads still overlap every Swap.
 */
static void* churner(void* arg) {
    (void)arg;
    const struct timespec pause = {0, 200 * 1000}; /* 200 us */
    while (!atomic_load(&g_done)) {
        void* h = dlopen(COVERAGE_PROVIDER, RTLD_NOW | RTLD_LOCAL);
        if (h == NULL) {
            fprintf(stderr, "stress: dlopen %s: %s\n", COVERAGE_PROVIDER, dlerror());
            atomic_fetch_add(&g_failures, 1);
            return NULL;
        }
        dlclose(h);
        nanosleep(&pause, NULL);
    }
    return NULL;
}

int main(void) {
    capi_clean_environment();
    /* Both dense Slots resolve to fixture A, each with the Gap fixture as its
     * Baseline provider, so every later provider request is a Swap. */
    const blasius_provider_spec a = fixture(1, 0);
    const blasius_provider_spec a64 = fixture(1, 1);
    const blasius_provider_spec b = baseline(0);
    const blasius_provider_spec b64 = baseline(1);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &a64), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_baseline(BLASIUS_DENSE_LP64, &b), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_baseline(BLASIUS_DENSE_ILP64, &b64), BLASIUS_STATUS_OK);
    CHECK(blasius_cblas_ddot(3, kOnes, 1, kOnes, 1) == 3.0);
    CHECK(blasius_cblas_ddot_64(3, kOnes, 1, kOnes, 1) == 3.0);

    pthread_t churn;
    CHECK(pthread_create(&churn, NULL, churner, NULL) == 0);
    pthread_t threads[kThreads];
    for (int t = 0; t < kThreads; ++t) {
        CHECK(pthread_create(&threads[t], NULL, worker, (void*)(size_t)t) == 0);
    }
    for (int t = 0; t < kThreads; ++t) {
        CHECK(pthread_join(threads[t], NULL) == 0);
    }
    atomic_store(&g_done, 1);
    CHECK(pthread_join(churn, NULL) == 0);

    const int failures = atomic_load(&g_failures);
    if (failures != 0) {
        fprintf(stderr, "stress: %d failure(s)\n", failures);
        return 1;
    }
    printf("stress: %d threads x up to %d iterations, no failures\n", kThreads, kIterations);
    return 0;
}
