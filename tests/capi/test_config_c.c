/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_config_c.c
 * @brief The configuration C ABI, from C11 with no C++ in the translation unit,
 *        against the real libblasius and the Swap fixture providers.
 *
 * Each case runs in its own process (`test_config_c <case>`): configuration
 * resolves once per process.
 *
 * Fixtures: SWAP_PROVIDER_A and _B (prefix fx_, ILP64 suffix 64_), whose
 * cblas_ddot returns the tag (1 or 2) times the dot product.
 */
#define _POSIX_C_SOURCE 200809L

#define BLASIUS_PREFIXED
#include <pthread.h>

#include "blasius/blasius.h"
#include "blasius_private.h"
#include "capi_test.h"

#ifndef SWAP_PROVIDER_A
#error "SWAP_PROVIDER_A / SWAP_PROVIDER_B must name the Swap fixture libraries"
#endif
#ifndef OMP_PROVIDER_A
#error "OMP_PROVIDER_A / OMP_PROVIDER_B must name the OpenMP-served fixture libraries"
#endif

static const char* g_exe = NULL; /* basename of this executable */

static const double kOnes[3] = {1.0, 1.0, 1.0};

/* Which fixture serves dense LP64 / ILP64: 1 (A), 2 (B), 0 (neither). */
static int lp64_tag(void) {
    const double r = blasius_cblas_ddot(3, kOnes, 1, kOnes, 1);
    return r == 3.0 ? 1 : r == 6.0 ? 2 : 0;
}

static int ilp64_tag(void) {
    const double r = blasius_cblas_ddot_64(3, kOnes, 1, kOnes, 1);
    return r == 3.0 ? 1 : r == 6.0 ? 2 : 0;
}

static blasius_provider_spec fixture(const char* path, int ilp64) {
    blasius_provider_spec s = {0};
    s.path = path;
    s.prefix = "fx_";
    s.suffix = ilp64 ? "64_" : "";
    return s;
}

static blasius_provider_spec word(const char* name) {
    blasius_provider_spec s = {0};
    s.name = name;
    return s;
}

/* The caller object is this executable. */
static int is_me(blasius_caller c) { return c.object != NULL && capi_streq(capi_base(c.object), g_exe) && c.file == NULL; }

/* `field` of `slot` has `value` from `source`, and (for the programmatic
 * tiers) this executable as its caller. */
static void expect_field(blasius_field field, blasius_slot slot, const char* value, blasius_source source) {
    capi_explained e;
    CHECK_STATUS(capi_explain(field, slot, &e), BLASIUS_STATUS_OK);
    if (!capi_streq(e.p.value, value) || e.p.source != source) {
        fprintf(stderr, "field %d slot %d: got '%s' from source %d, expected '%s' from %d\n", (int)field, (int)slot,
                e.p.value ? e.p.value : "(null)", (int)e.p.source, value, (int)source);
        exit(1);
    }
    if (source == BLASIUS_SOURCE_APPLICATION || source == BLASIUS_SOURCE_CONSUMER_DEFAULT) {
        if (!is_me(e.p.caller)) {
            fprintf(stderr, "field %d: caller '%s', expected this executable '%s'\n", (int)field,
                    e.p.caller.object ? e.p.caller.object : "(null)", g_exe);
            exit(1);
        }
        CHECK(e.p.origin == NULL);
    }
    capi_release(&e);
}

/* The shadowed list of `field` holds a request from `source` with `value`, `reason`. */
static const blasius_shadowed* find_shadowed(const blasius_provenance* p, blasius_source source, const char* value,
                                             blasius_shadow_reason reason) {
    for (size_t i = 0; i < p->n_shadowed; ++i) {
        const blasius_shadowed* s = &p->shadowed[i];
        if (s->source == source && capi_streq(s->value, value) && s->reason == reason) { return s; }
    }
    return NULL;
}

static void expect_shadowed(blasius_field field, blasius_slot slot, blasius_source source, const char* value,
                            blasius_shadow_reason reason) {
    capi_explained e;
    CHECK_STATUS(capi_explain(field, slot, &e), BLASIUS_STATUS_OK);
    const blasius_shadowed* s = find_shadowed(&e.p, source, value, reason);
    if (s == NULL) {
        fprintf(stderr, "field %d slot %d: no shadowed request '%s' from source %d with reason %d among %zu\n", (int)field, (int)slot,
                value, (int)source, (int)reason, e.p.n_shadowed);
        exit(1);
    }
    if (source == BLASIUS_SOURCE_APPLICATION || source == BLASIUS_SOURCE_CONSUMER_DEFAULT) { CHECK(is_me(s->caller)); }
    CHECK(s->detail != NULL);
    capi_release(&e);
}

/* ---- every field, both tiers ------------------------------------------- */

/* A Consumer default reads back as consumer_default; an Application
 * override then wins and the default is shadowed as lower_tier. */
static int case_fields(void) {
    const blasius_slot slots[] = {BLASIUS_DENSE_LP64, BLASIUS_DENSE_ILP64, BLASIUS_SPARSE_LP64, BLASIUS_SPARSE_ILP64};
    for (size_t i = 0; i < sizeof slots / sizeof slots[0]; ++i) {
        const blasius_slot s = slots[i];
        const blasius_provider_spec consumer = word("openblas");
        const blasius_provider_spec app = word("mkl");
        const int sparse = s == BLASIUS_SPARSE_LP64 || s == BLASIUS_SPARSE_ILP64;
        expect_field(BLASIUS_FIELD_BASELINE, s, sparse ? "reference" : "shipped-baseline", BLASIUS_SOURCE_DEFAULT_SEARCH);
        CHECK_STATUS(blasius_default_provider(s, &consumer), BLASIUS_STATUS_OK);
        expect_field(BLASIUS_FIELD_PROVIDER, s, "openblas", BLASIUS_SOURCE_CONSUMER_DEFAULT);
        CHECK_STATUS(blasius_set_provider(s, &app), BLASIUS_STATUS_OK);
        expect_field(BLASIUS_FIELD_PROVIDER, s, "mkl", BLASIUS_SOURCE_APPLICATION);
        expect_shadowed(BLASIUS_FIELD_PROVIDER, s, BLASIUS_SOURCE_CONSUMER_DEFAULT, "openblas", BLASIUS_SHADOW_LOWER_TIER);

        blasius_provider_spec cb = word("openblas");
        cb.threading = BLASIUS_THREADING_SERIAL;
        CHECK_STATUS(blasius_default_baseline(s, &cb), BLASIUS_STATUS_OK);
        expect_field(BLASIUS_FIELD_BASELINE, s, "openblas,threading=serial", BLASIUS_SOURCE_CONSUMER_DEFAULT);
        const blasius_provider_spec ab = fixture("/opt/blas/libmyblas.so", 0);
        CHECK_STATUS(blasius_set_baseline(s, &ab), BLASIUS_STATUS_OK);
        expect_field(BLASIUS_FIELD_BASELINE, s, "/opt/blas/libmyblas.so,prefix=fx_,suffix=", BLASIUS_SOURCE_APPLICATION);
        expect_shadowed(BLASIUS_FIELD_BASELINE, s, BLASIUS_SOURCE_CONSUMER_DEFAULT, "openblas,threading=serial", BLASIUS_SHADOW_LOWER_TIER);

        const char* corder[] = {"aocl", "mkl"};
        const char* aorder[] = {"armpl"};
        CHECK_STATUS(blasius_default_auto_order(s, corder, 2), BLASIUS_STATUS_OK);
        expect_field(BLASIUS_FIELD_AUTO_ORDER, s, "aocl,mkl", BLASIUS_SOURCE_CONSUMER_DEFAULT);
        CHECK_STATUS(blasius_set_auto_order(s, aorder, 1), BLASIUS_STATUS_OK);
        expect_field(BLASIUS_FIELD_AUTO_ORDER, s, "armpl", BLASIUS_SOURCE_APPLICATION);
        expect_shadowed(BLASIUS_FIELD_AUTO_ORDER, s, BLASIUS_SOURCE_CONSUMER_DEFAULT, "aocl,mkl", BLASIUS_SHADOW_LOWER_TIER);
    }

    /* _ALL reaches both widths: a word is fine there. */
    const blasius_provider_spec all = word("aocl");
    CHECK_STATUS(blasius_default_provider(BLASIUS_DENSE_ALL, &all), BLASIUS_STATUS_OK);
    expect_shadowed(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_LP64, BLASIUS_SOURCE_CONSUMER_DEFAULT, "aocl", BLASIUS_SHADOW_LOWER_TIER);
    expect_shadowed(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_ILP64, BLASIUS_SOURCE_CONSUMER_DEFAULT, "aocl", BLASIUS_SHADOW_LOWER_TIER);

    /* Process-wide fields. The slot argument is ignored for them. */
    CHECK_STATUS(blasius_default_threads(2), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, "2", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    CHECK_STATUS(blasius_set_threads(4), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_THREADS, BLASIUS_SPARSE_ALL, "4", BLASIUS_SOURCE_APPLICATION);
    expect_shadowed(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, BLASIUS_SOURCE_CONSUMER_DEFAULT, "2", BLASIUS_SHADOW_LOWER_TIER);

    CHECK_STATUS(blasius_default_on_missing(BLASIUS_ON_MISSING_ABORT), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_ON_MISSING, BLASIUS_DENSE_LP64, "abort", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    CHECK_STATUS(blasius_set_on_missing(BLASIUS_ON_MISSING_BASELINE), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_ON_MISSING, BLASIUS_DENSE_LP64, "baseline", BLASIUS_SOURCE_APPLICATION);
    expect_shadowed(BLASIUS_FIELD_ON_MISSING, BLASIUS_DENSE_LP64, BLASIUS_SOURCE_CONSUMER_DEFAULT, "abort", BLASIUS_SHADOW_LOWER_TIER);

    expect_field(BLASIUS_FIELD_SPARSE_ON_MISSING, BLASIUS_DENSE_LP64, "(unset)", BLASIUS_SOURCE_DEFAULT_SEARCH);
    CHECK_STATUS(blasius_default_sparse_on_missing(BLASIUS_SPARSE_ON_MISSING_ABORT), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_SPARSE_ON_MISSING, BLASIUS_DENSE_LP64, "abort", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    CHECK_STATUS(blasius_set_sparse_on_missing(BLASIUS_SPARSE_ON_MISSING_STATUS), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_SPARSE_ON_MISSING, BLASIUS_SPARSE_LP64, "status", BLASIUS_SOURCE_APPLICATION);
    expect_shadowed(BLASIUS_FIELD_SPARSE_ON_MISSING, BLASIUS_DENSE_LP64, BLASIUS_SOURCE_CONSUMER_DEFAULT, "abort",
                    BLASIUS_SHADOW_LOWER_TIER);

    expect_field(BLASIUS_FIELD_FORTRAN_UNSERVED, BLASIUS_DENSE_LP64, "info", BLASIUS_SOURCE_DEFAULT_SEARCH);
    CHECK_STATUS(blasius_default_fortran_unserved(BLASIUS_FORTRAN_UNSERVED_ABORT), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_FORTRAN_UNSERVED, BLASIUS_DENSE_LP64, "abort", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    CHECK_STATUS(blasius_set_fortran_unserved(BLASIUS_FORTRAN_UNSERVED_INFO), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_FORTRAN_UNSERVED, BLASIUS_DENSE_LP64, "info", BLASIUS_SOURCE_APPLICATION);
    expect_shadowed(BLASIUS_FIELD_FORTRAN_UNSERVED, BLASIUS_DENSE_LP64, BLASIUS_SOURCE_CONSUMER_DEFAULT, "abort",
                    BLASIUS_SHADOW_LOWER_TIER);

    CHECK_STATUS(blasius_default_nancheck(BLASIUS_NANCHECK_OFF), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_NANCHECK, BLASIUS_DENSE_LP64, "off", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    CHECK_STATUS(blasius_set_nancheck(BLASIUS_NANCHECK_ON), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_NANCHECK, BLASIUS_DENSE_LP64, "on", BLASIUS_SOURCE_APPLICATION);
    expect_shadowed(BLASIUS_FIELD_NANCHECK, BLASIUS_DENSE_LP64, BLASIUS_SOURCE_CONSUMER_DEFAULT, "off", BLASIUS_SHADOW_LOWER_TIER);

    CHECK_STATUS(blasius_default_row_major(BLASIUS_ROW_MAJOR_FAST), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_ROW_MAJOR, BLASIUS_DENSE_LP64, "fast", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    CHECK_STATUS(blasius_set_row_major(BLASIUS_ROW_MAJOR_EXACT), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_ROW_MAJOR, BLASIUS_DENSE_LP64, "exact", BLASIUS_SOURCE_APPLICATION);
    expect_shadowed(BLASIUS_FIELD_ROW_MAJOR, BLASIUS_DENSE_LP64, BLASIUS_SOURCE_CONSUMER_DEFAULT, "fast", BLASIUS_SHADOW_LOWER_TIER);

    CHECK_STATUS(blasius_default_load(BLASIUS_LOAD_EAGER), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_LOAD, BLASIUS_DENSE_LP64, "eager", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    CHECK_STATUS(blasius_set_load(BLASIUS_LOAD_LAZY), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_LOAD, BLASIUS_DENSE_LP64, "lazy", BLASIUS_SOURCE_APPLICATION);
    expect_shadowed(BLASIUS_FIELD_LOAD, BLASIUS_DENSE_LP64, BLASIUS_SOURCE_CONSUMER_DEFAULT, "eager", BLASIUS_SHADOW_LOWER_TIER);

    CHECK_STATUS(blasius_default_log("info"), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_LOG, BLASIUS_DENSE_LP64, "info", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    CHECK_STATUS(blasius_set_log("warning"), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_LOG, BLASIUS_DENSE_LP64, "warning", BLASIUS_SOURCE_APPLICATION);
    expect_shadowed(BLASIUS_FIELD_LOG, BLASIUS_DENSE_LP64, BLASIUS_SOURCE_CONSUMER_DEFAULT, "info", BLASIUS_SHADOW_LOWER_TIER);

    CHECK_STATUS(blasius_default_preload(BLASIUS_PRELOAD_NAMED | BLASIUS_PRELOAD_GLOBAL), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_PRELOAD, BLASIUS_DENSE_LP64, "named,global", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    CHECK_STATUS(blasius_set_preload(BLASIUS_PRELOAD_NONE), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_PRELOAD, BLASIUS_DENSE_LP64, "none", BLASIUS_SOURCE_APPLICATION);
    expect_shadowed(BLASIUS_FIELD_PRELOAD, BLASIUS_DENSE_LP64, BLASIUS_SOURCE_CONSUMER_DEFAULT, "named,global", BLASIUS_SHADOW_LOWER_TIER);

    /* adapter_pin_libs is a list: unset reads "(none)", and an empty list clears it at its tier. */
    expect_field(BLASIUS_FIELD_ADAPTER_PIN_LIBS, BLASIUS_DENSE_LP64, "(none)", BLASIUS_SOURCE_DEFAULT_SEARCH);
    {
        const char* const consumer_libs[] = {"/opt/a/libpins_a.so", "/opt/b/libpins_b.so"};
        const char* const app_libs[] = {"/opt/c/libpins_c.so"};
        CHECK_STATUS(blasius_default_adapter_pin_libs(consumer_libs, 2), BLASIUS_STATUS_OK);
        expect_field(BLASIUS_FIELD_ADAPTER_PIN_LIBS, BLASIUS_DENSE_LP64, "/opt/a/libpins_a.so,/opt/b/libpins_b.so",
                     BLASIUS_SOURCE_CONSUMER_DEFAULT);
        CHECK_STATUS(blasius_set_adapter_pin_libs(app_libs, 1), BLASIUS_STATUS_OK);
        expect_field(BLASIUS_FIELD_ADAPTER_PIN_LIBS, BLASIUS_DENSE_LP64, "/opt/c/libpins_c.so", BLASIUS_SOURCE_APPLICATION);
        expect_shadowed(BLASIUS_FIELD_ADAPTER_PIN_LIBS, BLASIUS_DENSE_LP64, BLASIUS_SOURCE_CONSUMER_DEFAULT,
                        "/opt/a/libpins_a.so,/opt/b/libpins_b.so", BLASIUS_SHADOW_LOWER_TIER);
    }

    /* default_width is text only: no setter, but explain reports it. */
    expect_field(BLASIUS_FIELD_DEFAULT_WIDTH, BLASIUS_DENSE_LP64, "lp64", BLASIUS_SOURCE_DEFAULT_SEARCH);
    return 0;
}

/* ---- Consumer defaults: conflict, and late --------------------------------- */

static int case_consumer(void) {
    CHECK_STATUS(blasius_default_threads(2), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_default_threads(2), BLASIUS_STATUS_OK); /* the same again agrees */
    CHECK_STATUS(blasius_default_threads(3), BLASIUS_STATUS_SHADOWED);
    expect_field(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, "2", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    expect_shadowed(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, BLASIUS_SOURCE_CONSUMER_DEFAULT, "3", BLASIUS_SHADOW_CONFLICT);

    const blasius_provider_spec a = fixture(SWAP_PROVIDER_A, 0);
    const blasius_provider_spec b = fixture(SWAP_PROVIDER_B, 0);
    CHECK_STATUS(blasius_default_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_default_provider(BLASIUS_DENSE_LP64, &b), BLASIUS_STATUS_SHADOWED);
    capi_explained e;
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(e.p.source == BLASIUS_SOURCE_CONSUMER_DEFAULT && strstr(e.p.value, "swap_provider_a") != NULL);
    CHECK(e.p.n_shadowed == 1 && e.p.shadowed[0].reason == BLASIUS_SHADOW_CONFLICT);
    CHECK(strstr(e.p.shadowed[0].value, "swap_provider_b") != NULL && is_me(e.p.shadowed[0].caller));
    capi_release(&e);

    /* First call: dense LP64 resolves to the first Consumer default. */
    CHECK(lp64_tag() == 1);

    /* After resolution a Consumer default never Swaps. */
    CHECK_STATUS(blasius_default_provider(BLASIUS_DENSE_LP64, &b), BLASIUS_STATUS_ALREADY_RESOLVED);
    CHECK(lp64_tag() == 1);
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(strstr(e.p.value, "swap_provider_a") != NULL);
    int late = 0;
    for (size_t i = 0; i < e.p.n_shadowed; ++i) {
        const blasius_shadowed* s = &e.p.shadowed[i];
        late += s->reason == BLASIUS_SHADOW_LATE && s->source == BLASIUS_SOURCE_CONSUMER_DEFAULT &&
            strstr(s->value, "swap_provider_b") != NULL && is_me(s->caller);
    }
    CHECK(late == 1);
    capi_release(&e);

    /* The process-wide fields resolved with the first Slot. */
    CHECK_STATUS(blasius_default_nancheck(BLASIUS_NANCHECK_OFF), BLASIUS_STATUS_ALREADY_RESOLVED);
    expect_shadowed(BLASIUS_FIELD_NANCHECK, BLASIUS_DENSE_LP64, BLASIUS_SOURCE_CONSUMER_DEFAULT, "off", BLASIUS_SHADOW_LATE);
    CHECK_STATUS(blasius_default_threads(5), BLASIUS_STATUS_ALREADY_RESOLVED);
    expect_field(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, "2", BLASIUS_SOURCE_CONSUMER_DEFAULT);

    /* A slot that has not resolved still takes Consumer defaults. */
    CHECK_STATUS(blasius_default_baseline(BLASIUS_DENSE_ILP64, &b), BLASIUS_STATUS_OK);

    /* Any other Application override applies from then on. */
    CHECK_STATUS(blasius_set_threads(1), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, "1", BLASIUS_SOURCE_APPLICATION);
    CHECK_STATUS(blasius_set_nancheck(BLASIUS_NANCHECK_OFF), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_NANCHECK, BLASIUS_DENSE_LP64, "off", BLASIUS_SOURCE_APPLICATION);
    return 0;
}

/* ---- Swap through blasius_set_provider ------------------------------------ */

static int case_swap(void) {
    blasius_provider_spec a = fixture(SWAP_PROVIDER_A, 0);
    a.omp = BLASIUS_OMP_INTEL;
    const blasius_provider_spec b = fixture(SWAP_PROVIDER_B, 0);

    /* Before resolution: configuration. */
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK(lp64_tag() == 1);

    /* After: a Swap. */
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &b), BLASIUS_STATUS_OK);
    CHECK(lp64_tag() == 2);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK(lp64_tag() == 1);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &b), BLASIUS_STATUS_OK);
    CHECK(lp64_tag() == 2);

    /* A Swap to an unopenable path fails, and the old provider keeps serving
     * and stays the configured one. */
    const blasius_provider_spec missing = fixture("/nonexistent/libblasius_no_such_provider.so", 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &missing), BLASIUS_STATUS_LIBRARY_NOT_FOUND);
    CHECK(lp64_tag() == 2);
    capi_explained e;
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(strstr(e.p.value, "swap_provider_b") != NULL && e.p.source == BLASIUS_SOURCE_APPLICATION);
    capi_release(&e);

    /* A library that opens but does not respond. */
    blasius_provider_spec silent = fixture(SWAP_PROVIDER_A, 0);
    silent.prefix = "nope_";
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &silent), BLASIUS_STATUS_SYMBOL_NOT_FOUND);
    CHECK(lp64_tag() == 2);

    /* A prepare refusal: two providers each served by its own copy of an LLVM-family OpenMP
     * runtime. The second is refused with its own status, and the old provider
     * serves. */
    blasius_provider_spec omp_a = {0};
    omp_a.path = OMP_PROVIDER_A;
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &omp_a), BLASIUS_STATUS_OK);
    CHECK(blasius_cblas_ddot_64(3, kOnes, 1, kOnes, 1) == 11003.0);
    blasius_provider_spec omp_b = {0};
    omp_b.path = OMP_PROVIDER_B;
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &omp_b), BLASIUS_STATUS_REFUSED_OPENMP_FAMILY);
    CHECK(blasius_cblas_ddot_64(3, kOnes, 1, kOnes, 1) == 11003.0);
    CHECK(lp64_tag() == 2);
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_ILP64, &e), BLASIUS_STATUS_OK);
    CHECK(strstr(e.p.value, "provider_omp_a") != NULL);
    capi_release(&e);

    /* provider = auto after resolution is a Swap to the best available
     * provider. With an empty auto_order (whatever this machine has
     * installed) that is the Baseline provider. */
    CHECK_STATUS(blasius_set_auto_order(BLASIUS_DENSE_LP64, NULL, 0), BLASIUS_STATUS_OK);
    const blasius_provider_spec autow = word("auto");
    if (!TEST_SHIPPED_BASELINE) { /* nothing to swap to: the old provider serves */
        CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &autow), BLASIUS_STATUS_NO_PROVIDER);
        CHECK(lp64_tag() == 2);
        return 0;
    }
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &autow), BLASIUS_STATUS_OK);
    CHECK(lp64_tag() == 1); /* the Baseline provider's plain dot product */
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(capi_streq(e.p.value, "auto"));
    CHECK(e.p.source == BLASIUS_SOURCE_APPLICATION);
    capi_release(&e);

    /* A Swap to auto with a name-decoration key is refused before any search,
     * and the Slot keeps what it had. */
    blasius_provider_spec auto_suffix = word("auto");
    auto_suffix.suffix = "64_";
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &auto_suffix), BLASIUS_STATUS_BAD_VALUE);
    CHECK(lp64_tag() == 1);
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(capi_streq(e.p.value, "auto"));
    capi_release(&e);
    return 0;
}

/* ---- invalid input ---------------------------------------------------------- */

static void expect_invalid_provider(const blasius_provider_spec* spec, blasius_slot slot, blasius_status want) {
    CHECK_STATUS(blasius_set_provider(slot, spec), want);
    CHECK_STATUS(blasius_default_provider(slot, spec), want);
    CHECK_STATUS(blasius_set_baseline(slot, spec), want);
    CHECK_STATUS(blasius_default_baseline(slot, spec), want);
}

static void invalid_inputs(void) {
    const blasius_provider_spec none = {0};
    expect_invalid_provider(&none, BLASIUS_DENSE_LP64, BLASIUS_STATUS_INCOMPLETE_IDENTITY);
    blasius_provider_spec mangling_only = {0};
    mangling_only.prefix = "fx_";
    expect_invalid_provider(&mangling_only, BLASIUS_DENSE_ALL, BLASIUS_STATUS_INCOMPLETE_IDENTITY);

    /* A path or lib= cannot serve both widths. */
    const blasius_provider_spec path = fixture(SWAP_PROVIDER_A, 0);
    expect_invalid_provider(&path, BLASIUS_DENSE_ALL, BLASIUS_STATUS_BAD_VALUE);
    expect_invalid_provider(&path, BLASIUS_SPARSE_ALL, BLASIUS_STATUS_BAD_VALUE);
    blasius_provider_spec lib = {0};
    lib.lib = "libopenblas.so.0";
    expect_invalid_provider(&lib, BLASIUS_DENSE_ALL, BLASIUS_STATUS_BAD_VALUE);

    blasius_provider_spec two = word("mkl");
    two.path = "/opt/lib/libmkl_rt.so";
    expect_invalid_provider(&two, BLASIUS_DENSE_LP64, BLASIUS_STATUS_BAD_VALUE);
    blasius_provider_spec bad_enum = word("mkl");
    bad_enum.binding = (blasius_binding)99;
    expect_invalid_provider(&bad_enum, BLASIUS_DENSE_LP64, BLASIUS_STATUS_BAD_VALUE);
    /* 257 is BLASIUS_BINDING_RUNTIME_LOAD in its low byte: still out of range. */
    bad_enum.binding = (blasius_binding)257;
    expect_invalid_provider(&bad_enum, BLASIUS_DENSE_LP64, BLASIUS_STATUS_BAD_VALUE);
    blasius_provider_spec bad_word = word("mkl,threading=serial");
    expect_invalid_provider(&bad_word, BLASIUS_DENSE_LP64, BLASIUS_STATUS_BAD_VALUE);
    expect_invalid_provider(NULL, BLASIUS_DENSE_LP64, BLASIUS_STATUS_BAD_VALUE);
    const blasius_provider_spec mkl = word("mkl");
    expect_invalid_provider(&mkl, (blasius_slot)6, BLASIUS_STATUS_BAD_VALUE);
    expect_invalid_provider(&mkl, (blasius_slot)-1, BLASIUS_STATUS_BAD_VALUE);
    const blasius_provider_spec autow = word("auto");
    CHECK_STATUS(blasius_set_baseline(BLASIUS_DENSE_LP64, &autow), BLASIUS_STATUS_BAD_VALUE);
    /* path= on auto, and each name-decoration key on auto: the same refusal. */
    blasius_provider_spec auto_path = word("auto");
    auto_path.path = "/opt/lib/libfoo.so";
    expect_invalid_provider(&auto_path, BLASIUS_DENSE_LP64, BLASIUS_STATUS_BAD_VALUE);
    for (int k = 0; k < 4; ++k) {
        blasius_provider_spec decorated = word("auto");
        const char** key[] = {&decorated.prefix, &decorated.suffix, &decorated.fortran_prefix, &decorated.fortran_suffix};
        *key[k] = "64_";
        expect_invalid_provider(&decorated, BLASIUS_DENSE_LP64, BLASIUS_STATUS_BAD_VALUE);
        expect_invalid_provider(&decorated, BLASIUS_DENSE_ALL, BLASIUS_STATUS_BAD_VALUE);
        expect_invalid_provider(&decorated, BLASIUS_SPARSE_ILP64, BLASIUS_STATUS_BAD_VALUE);
    }

    const char* with_auto[] = {"mkl", "auto"};
    const char* with_keys[] = {"mkl,threading=serial"};
    const char* with_null[] = {"mkl", NULL};
    const char* with_path[] = {"/opt/lib/libmkl_rt.so"};
    CHECK_STATUS(blasius_set_auto_order(BLASIUS_DENSE_LP64, with_auto, 2), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_default_auto_order(BLASIUS_DENSE_LP64, with_keys, 1), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_auto_order(BLASIUS_DENSE_LP64, with_null, 2), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_auto_order(BLASIUS_DENSE_LP64, with_path, 1), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_auto_order(BLASIUS_DENSE_LP64, NULL, 1), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_auto_order((blasius_slot)9, with_keys, 0), BLASIUS_STATUS_BAD_VALUE);

    CHECK_STATUS(blasius_set_threads(-1), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_default_threads(-8), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_on_missing((blasius_on_missing)7), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_default_on_missing((blasius_on_missing)-1), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_on_missing((blasius_on_missing)BLASIUS_SPARSE_ON_MISSING_STATUS), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_sparse_on_missing((blasius_sparse_on_missing)3), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_default_sparse_on_missing((blasius_sparse_on_missing)-1), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_fortran_unserved((blasius_fortran_unserved)2), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_default_fortran_unserved((blasius_fortran_unserved)-1), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_nancheck((blasius_nancheck)7), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_default_nancheck((blasius_nancheck)7), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_row_major((blasius_row_major)7), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_default_row_major((blasius_row_major)7), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_load((blasius_load)7), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_default_load((blasius_load)7), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_log(NULL), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_default_log(""), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_log("warn\ning"), BLASIUS_STATUS_BAD_VALUE);
    {
        const char* const comma[] = {"/a.so,/b.so"};
        const char* const empty[] = {""};
        const char* const with_null[] = {"/a.so", NULL};
        CHECK_STATUS(blasius_set_adapter_pin_libs(comma, 1), BLASIUS_STATUS_BAD_VALUE);
        CHECK_STATUS(blasius_set_adapter_pin_libs(empty, 1), BLASIUS_STATUS_BAD_VALUE);
        CHECK_STATUS(blasius_set_adapter_pin_libs(with_null, 2), BLASIUS_STATUS_BAD_VALUE);
        CHECK_STATUS(blasius_default_adapter_pin_libs(NULL, 1), BLASIUS_STATUS_BAD_VALUE);
    }
    CHECK_STATUS(blasius_set_preload(4), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_default_preload(0xffffffffu), BLASIUS_STATUS_BAD_VALUE);

    blasius_provenance p;
    size_t needed = 7;
    CHECK_STATUS(blasius_explain((blasius_field)42, BLASIUS_DENSE_LP64, &p, NULL, 0, &needed), BLASIUS_STATUS_BAD_VALUE);
    CHECK(needed == 0 && p.value == NULL);
    CHECK_STATUS(blasius_explain(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_ALL, &p, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_explain(BLASIUS_FIELD_BASELINE, (blasius_slot)17, &p, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_explain(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, NULL, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);

    /* Nothing above was recorded. */
    expect_field(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, "(unset)", BLASIUS_SOURCE_DEFAULT_SEARCH);
}

static int case_invalid(void) {
    CHECK_STATUS(blasius_set_config_file(NULL), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_set_config_text(NULL), BLASIUS_STATUS_BAD_VALUE);
    invalid_inputs();
    /* The same after resolution, where set_provider would Swap: still
     * refused before anything is opened. */
    const blasius_provider_spec a = fixture(SWAP_PROVIDER_A, 0);
    const blasius_provider_spec a64 = fixture(SWAP_PROVIDER_A, 1);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &a64), BLASIUS_STATUS_OK);
    CHECK(lp64_tag() == 1 && ilp64_tag() == 1);
    invalid_inputs();
    CHECK(lp64_tag() == 1 && ilp64_tag() == 1);
    return 0;
}

/* ---- config injection ------------------------------------------------------ */

static int case_config_text(void) {
    setenv("BLASIUS_THREADS", "4", 1);
    CHECK_STATUS(blasius_set_config_text("# injected\nthreads = 2\nnancheck = \"off\"\n"), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_default_nancheck(BLASIUS_NANCHECK_ON), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_default_row_major(BLASIUS_ROW_MAJOR_FAST), BLASIUS_STATUS_OK);

    /* File rank: above the Consumer default ... */
    capi_explained e;
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_NANCHECK, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(capi_streq(e.p.value, "off") && e.p.source == BLASIUS_SOURCE_FILE);
    CHECK(e.p.origin != NULL && strncmp(e.p.origin, "<injected>", 10) == 0);
    CHECK(find_shadowed(&e.p, BLASIUS_SOURCE_CONSUMER_DEFAULT, "on", BLASIUS_SHADOW_LOWER_TIER) != NULL);
    capi_release(&e);
    expect_field(BLASIUS_FIELD_ROW_MAJOR, BLASIUS_DENSE_LP64, "fast", BLASIUS_SOURCE_CONSUMER_DEFAULT);

    /* ... and below the environment. */
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(capi_streq(e.p.value, "4") && e.p.source == BLASIUS_SOURCE_ENV && capi_streq(e.p.origin, "BLASIUS_THREADS"));
    const blasius_shadowed* s = find_shadowed(&e.p, BLASIUS_SOURCE_FILE, "2", BLASIUS_SHADOW_LOWER_TIER);
    CHECK(s != NULL && s->origin != NULL && strncmp(s->origin, "<injected>", 10) == 0);
    capi_release(&e);

    /* An Application override still beats the environment. */
    CHECK_STATUS(blasius_set_threads(6), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, "6", BLASIUS_SOURCE_APPLICATION);

    /* After first use (the explain above read the sources) injection is refused. */
    CHECK_STATUS(blasius_set_config_text("threads = 9\n"), BLASIUS_STATUS_ALREADY_RESOLVED);
    CHECK_STATUS(blasius_set_config_file("/nonexistent/blasius.toml"), BLASIUS_STATUS_ALREADY_RESOLVED);
    expect_field(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, "6", BLASIUS_SOURCE_APPLICATION);
    return 0;
}

/* Injection is refused once a BLAS call made first use, even with no explain. */
static int case_config_after_call(void) {
    const blasius_provider_spec a = fixture(SWAP_PROVIDER_A, 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK(lp64_tag() == 1);
    CHECK_STATUS(blasius_set_config_text("threads = 9\n"), BLASIUS_STATUS_ALREADY_RESOLVED);
    CHECK_STATUS(blasius_set_config_file("/nonexistent/blasius.toml"), BLASIUS_STATUS_ALREADY_RESOLVED);
    expect_field(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, "(unset)", BLASIUS_SOURCE_DEFAULT_SEARCH);
    return 0;
}

/* ---- buffer protocol --------------------------------------------------------- */

static int case_buffer(void) {
    CHECK_STATUS(blasius_default_log("info"), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_default_log("debug"), BLASIUS_STATUS_SHADOWED);
    CHECK_STATUS(blasius_set_log("error"), BLASIUS_STATUS_OK);

    blasius_provenance p;
    size_t needed = 0;
    CHECK_STATUS(blasius_explain(BLASIUS_FIELD_LOG, BLASIUS_DENSE_LP64, &p, NULL, 0, &needed), BLASIUS_STATUS_BUFFER_TOO_SMALL);
    CHECK(needed > 2 * sizeof(blasius_shadowed));
    CHECK(p.value == NULL && p.shadowed == NULL && p.n_shadowed == 0);

    /* One byte short is too small too, and reports the same size. */
    char* raw = malloc(needed + 1);
    CHECK(raw != NULL);
    size_t again = 0;
    CHECK_STATUS(blasius_explain(BLASIUS_FIELD_LOG, BLASIUS_DENSE_LP64, &p, raw, needed - 1, &again), BLASIUS_STATUS_BUFFER_TOO_SMALL);
    CHECK(again == needed);

    /* The size needed is enough at any alignment. */
    for (size_t offset = 0; offset < 2; ++offset) {
        memset(raw, 0x5a, needed + 1);
        CHECK_STATUS(blasius_explain(BLASIUS_FIELD_LOG, BLASIUS_DENSE_LP64, &p, raw + offset, needed, &again), BLASIUS_STATUS_OK);
        CHECK(again == needed);
        CHECK(capi_streq(p.value, "error") && p.source == BLASIUS_SOURCE_APPLICATION && is_me(p.caller));
        CHECK(p.n_shadowed == 2);
        CHECK((const char*)p.shadowed >= raw + offset && (const char*)(p.shadowed + 2) <= raw + offset + needed);
        CHECK(((size_t)p.shadowed % sizeof(void*)) == 0);
        CHECK(p.value >= raw + offset && p.value < raw + offset + needed);
        CHECK(capi_streq(p.shadowed[0].value, "info") && p.shadowed[0].reason == BLASIUS_SHADOW_LOWER_TIER);
        CHECK(capi_streq(p.shadowed[1].value, "debug") && p.shadowed[1].reason == BLASIUS_SHADOW_CONFLICT);
        CHECK(is_me(p.shadowed[0].caller) && is_me(p.shadowed[1].caller));
    }
    free(raw);
    return 0;
}

/* ---- Python attribution --------------------------------------------------------- */

static void* other_thread(void* arg) {
    (void)arg;
    /* The attribution set on the main thread is not this thread's. */
    if (blasius_default_row_major(BLASIUS_ROW_MAJOR_FAST) != BLASIUS_STATUS_OK) { return (void*)1; }
    return NULL;
}

static int case_attribution(void) {
    blasius_private_attribute_next("mypkg.linalg", "/site/mypkg/linalg.py");
    CHECK_STATUS(blasius_default_threads(2), BLASIUS_STATUS_OK);
    capi_explained e;
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(capi_streq(e.p.caller.object, "mypkg.linalg") && capi_streq(e.p.caller.file, "/site/mypkg/linalg.py"));
    capi_release(&e);

    /* Consumed: the next request is this executable's again. */
    CHECK_STATUS(blasius_default_nancheck(BLASIUS_NANCHECK_OFF), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_NANCHECK, BLASIUS_DENSE_LP64, "off", BLASIUS_SOURCE_CONSUMER_DEFAULT);

    /* Per thread: another thread's request does not pick it up. */
    blasius_private_attribute_next("othermod", NULL);
    pthread_t t;
    void* rc = (void*)1;
    CHECK(pthread_create(&t, NULL, other_thread, NULL) == 0);
    CHECK(pthread_join(t, &rc) == 0 && rc == NULL);
    expect_field(BLASIUS_FIELD_ROW_MAJOR, BLASIUS_DENSE_LP64, "fast", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    /* ... while the next request here does. */
    const char* order[] = {"mkl"};
    CHECK_STATUS(blasius_set_auto_order(BLASIUS_SPARSE_LP64, order, 1), BLASIUS_STATUS_OK);
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_AUTO_ORDER, BLASIUS_SPARSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(capi_streq(e.p.caller.object, "othermod") && e.p.caller.file == NULL);
    capi_release(&e);

    /* Cleared by (NULL, NULL); a later call replaces an earlier one. */
    blasius_private_attribute_next("gone", "gone.py");
    blasius_private_attribute_next(NULL, NULL);
    CHECK_STATUS(blasius_set_load(BLASIUS_LOAD_LAZY), BLASIUS_STATUS_OK);
    expect_field(BLASIUS_FIELD_LOAD, BLASIUS_DENSE_LP64, "lazy", BLASIUS_SOURCE_APPLICATION);
    blasius_private_attribute_next("first", NULL);
    blasius_private_attribute_next("second", "second.py");
    CHECK_STATUS(blasius_set_log("info"), BLASIUS_STATUS_OK);
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_LOG, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(capi_streq(e.p.caller.object, "second") && capi_streq(e.p.caller.file, "second.py"));
    capi_release(&e);
    return 0;
}

/* ---- status names ------------------------------------------------------------------ */

static int case_status_names(void) {
    CHECK(capi_streq(blasius_status_string(BLASIUS_STATUS_OK), "ok"));
    CHECK(capi_streq(blasius_status_string(BLASIUS_STATUS_ALREADY_RESOLVED), "already_resolved"));
    CHECK(capi_streq(blasius_status_string(BLASIUS_STATUS_REFUSED_OPENMP_FAMILY), "refused_openmp_family"));
    CHECK(capi_streq(blasius_status_string((blasius_status)999), "unknown"));
    /* Every value has its own name. */
    for (int i = BLASIUS_STATUS_OK; i <= BLASIUS_STATUS_UNSERVED; ++i) {
        CHECK(!capi_streq(blasius_status_string((blasius_status)i), "unknown"));
        for (int j = BLASIUS_STATUS_OK; j < i; ++j) {
            CHECK(!capi_streq(blasius_status_string((blasius_status)i), blasius_status_string((blasius_status)j)));
        }
    }
    return 0;
}

int main(int argc, char** argv) {
    capi_clean_environment();
    g_exe = capi_base(argv[0]);
    if (argc != 2) {
        fprintf(stderr, "usage: %s <case>\n", argv[0]);
        return 2;
    }
    const char* c = argv[1];
    if (strcmp(c, "fields") == 0) { return case_fields(); }
    if (strcmp(c, "consumer") == 0) { return case_consumer(); }
    if (strcmp(c, "swap") == 0) { return case_swap(); }
    if (strcmp(c, "invalid") == 0) { return case_invalid(); }
    if (strcmp(c, "config_text") == 0) { return case_config_text(); }
    if (strcmp(c, "config_after_call") == 0) { return case_config_after_call(); }
    if (strcmp(c, "buffer") == 0) { return case_buffer(); }
    if (strcmp(c, "attribution") == 0) { return case_attribution(); }
    if (strcmp(c, "status_names") == 0) { return case_status_names(); }
    fprintf(stderr, "unknown case '%s'\n", c);
    return 2;
}
