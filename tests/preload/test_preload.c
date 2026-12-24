/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_preload.c
 * @brief The `preload` provider source, end to end against the real libblasius:
 *
 *   test_preload <scenario> <fixture A> <fixture B> [args...]
 *
 * The CTest entry sets the preload variable (LD_PRELOAD; DYLD_INSERT_LIBRARIES
 * on macOS) as each scenario needs. Fixture A (swap fixture, `fx_` names) is
 * the Baseline provider of both widths throughout, so a Gap, or a Slot that
 * fell back to the Default search, answers from it: cblas_ddot of three ones
 * gives 3, LAPACKE_dgesv gives 100. A fake preload answers FAKE_TAG * 1000 + n
 * (+ 100 for its `_64` names).
 *
 * Scenarios:
 *   serve <compat consumer> <prefixed consumer> <fake>
 *       LP64 calls from a prefixed and a compat Consumer reach the preload
 *       through dispatch; ILP64 routines it lacks are Gaps.
 *   refuse <all|widthless|ilp64> <fake>
 *       a plain-named ILP64 preload no preset knows: refused unless the
 *       configuration states ILP64, and never taken as LP64.
 *   fallthrough <named,global|named> <fake in global scope>
 *       `named,global` falls through per width.
 *   preset <lp64|ilp64> <fake named like an OpenBLAS object>
 *       width and mangling from the preset matched on the object's name.
 *   global_own <none|preloaded> <fake>
 *       `global` skips BLASius's own objects (the executable links
 *       libblasius_override, whose forwarders are in global scope).
 *   off <unselected|none> <override consumer> <fake>
 *       with the source off, one Warning names the preload, and the scan
 *       reports the Consumer bound to it.
 *   swap <override consumer> <fake>
 *       a Slot swaps away from the preload source and back.
 *   own <libblasius> <libblasius_override>
 *       BLASius's own libraries named as a provider by path, under a symlink
 *       of another name too, are refused and the old provider keeps serving.
 *   own_config <libblasius_override>
 *       the same from the environment: the Slot falls back.
 */
#define _GNU_SOURCE /* RTLD_DEFAULT, strndup */

#define BLASIUS_PREFIXED
#include <dlfcn.h>
#include <unistd.h>

#include "blasius/blasius.h"
#include "capi_test.h"

#if defined(__APPLE__)
#define PRELOAD_VAR "DYLD_INSERT_LIBRARIES"
#else
#define PRELOAD_VAR "LD_PRELOAD"
#endif

typedef double (*call_fn)(void);
typedef long long (*dgesv64_fn)(int, long long, long long, double*, long long, long long*, double*, long long);

static const double kOnes[3] = {1.0, 1.0, 1.0};
static const char* g_a;
static const char* g_b;

static blasius_provider_spec fixture(const char* path, int ilp64) {
    blasius_provider_spec s = {0};
    s.path = path;
    s.prefix = "fx_";
    s.suffix = ilp64 ? "64_" : "";
    return s;
}

static blasius_provider_spec preload_spec(const char* suffix) {
    blasius_provider_spec s = {0};
    s.name = "preload";
    s.suffix = suffix;
    return s;
}

/* Fixture A serves every Gap, and every Slot that falls back. */
static void baseline_a(void) {
    const blasius_provider_spec a64 = fixture(g_a, 1);
    const blasius_provider_spec a32 = fixture(g_a, 0);
    CHECK_STATUS(blasius_set_baseline(BLASIUS_DENSE_LP64, &a32), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_baseline(BLASIUS_DENSE_ILP64, &a64), BLASIUS_STATUS_OK);
}

static void* open_or_die(const char* path, int flags) {
    void* h = dlopen(path, flags);
    if (h == NULL) {
        fprintf(stderr, "dlopen %s: %s\n", path, dlerror());
        exit(1);
    }
    return h;
}

static call_fn symbol(void* h, const char* name) {
    call_fn f = (call_fn)dlsym(h, name);
    CHECK(f != NULL);
    return f;
}

typedef struct slot_report {
    blasius_slot_info info;
    char buf[4096];
} slot_report;

static void slot_info(blasius_slot slot, slot_report* r) {
    CHECK_STATUS(blasius_get_slot_info(slot, &r->info, r->buf, sizeof r->buf, NULL), BLASIUS_STATUS_OK);
    printf("slot %s: %s (binding %d, prefix '%s', suffix '%s', swaps %llu); last failure: %s\n",
           slot == BLASIUS_DENSE_LP64 ? "lp64" : "ilp64", r->info.library_path ? r->info.library_path : "-", (int)r->info.binding,
           r->info.prefix ? r->info.prefix : "-", r->info.suffix ? r->info.suffix : "-", (unsigned long long)r->info.swap_count,
           r->info.last_failure ? r->info.last_failure : "none");
}

/* The Slot is served by the preload `object` (a file name). */
static void expect_preload(blasius_slot slot, const char* object, const char* suffix) {
    slot_report r;
    slot_info(slot, &r);
    CHECK(r.info.active && r.info.binding == BLASIUS_BINDING_PRELOAD);
    CHECK(capi_streq(capi_base(r.info.library_path), object));
    CHECK(capi_streq(r.info.prefix, "") && capi_streq(r.info.suffix, suffix));
}

/* The Slot is not served by the preload source; its last failure says `why`. */
static void expect_fell_back(blasius_slot slot, blasius_status status, const char* why) {
    slot_report r;
    slot_info(slot, &r);
    CHECK(r.info.active && r.info.binding != BLASIUS_BINDING_PRELOAD);
    CHECK(capi_streq(r.info.library_path, g_a));
    if (why != NULL) {
        CHECK(r.info.last_failure_status == status);
        CHECK(r.info.last_failure != NULL && strstr(r.info.last_failure, why) != NULL);
    }
}

typedef struct bypass_list {
    blasius_bypass_report r;
    void* buf;
} bypass_list;

static void get_bypasses(blasius_slot slot, bypass_list* out) {
    size_t cap = 0;
    out->buf = NULL;
    for (int attempt = 0; attempt < 16; ++attempt) {
        size_t needed = 0;
        const blasius_status st = blasius_get_bypasses(slot, &out->r, out->buf, cap, &needed);
        if (st != BLASIUS_STATUS_BUFFER_TOO_SMALL) {
            CHECK_STATUS(st, BLASIUS_STATUS_OK);
            return;
        }
        free(out->buf);
        cap = needed;
        out->buf = malloc(cap);
        CHECK(out->buf != NULL);
    }
    CHECK(!"blasius_get_bypasses kept growing");
}

/* The Slot's last scan lists exactly `consumer` -> `object` (file names), or nothing. */
static void expect_bypasses(blasius_slot slot, const char* consumer, const char* object) {
    bypass_list l;
    get_bypasses(slot, &l);
    for (size_t i = 0; i < l.r.n_bypasses; ++i) {
        printf("bypass: %s -> %s (%zu)\n", l.r.bypasses[i].consumer, l.r.bypasses[i].object, l.r.bypasses[i].routines);
    }
    if (consumer == NULL) {
        CHECK(l.r.n_bypasses == 0);
    } else {
        CHECK(l.r.n_bypasses == 1);
        CHECK(capi_streq(capi_base(l.r.bypasses[0].consumer), consumer));
        CHECK(capi_streq(capi_base(l.r.bypasses[0].object), object));
    }
    free(l.buf);
}

static void expect_provider_field(blasius_slot slot, const char* value, blasius_source source) {
    capi_explained e;
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_PROVIDER, slot, &e), BLASIUS_STATUS_OK);
    printf("provider = %s (source %d)\n", e.p.value, (int)e.p.source);
    CHECK(capi_streq(e.p.value, value) && e.p.source == source);
    capi_release(&e);
}

static double ddot32(void) { return blasius_cblas_ddot(3, kOnes, 1, kOnes, 1); }
static double ddot64(void) { return blasius_cblas_ddot_64(3, kOnes, 1, kOnes, 1); }

/* ------------------------------------------------------------------ serve */

static int serve(int argc, char** argv) {
    CHECK(argc == 3);
    const char* fake = capi_base(argv[2]);
    baseline_a();
    const blasius_provider_spec lp64 = preload_spec(NULL);
    const blasius_provider_spec ilp64 = preload_spec("_64");
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &lp64), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &ilp64), BLASIUS_STATUS_OK);

    void* compat = open_or_die(argv[0], RTLD_NOW | RTLD_LOCAL);
    void* prefixed = open_or_die(argv[1], RTLD_NOW | RTLD_LOCAL);

    /* LP64, through dispatch, from both kinds of Consumer. */
    const double via_prefixed = symbol(prefixed, "consumer_prefixed_ddot")();
    const double via_compat = symbol(compat, "consumer_ddot")();
    printf("prefixed Consumer: %g, compat Consumer: %g\n", via_prefixed, via_compat);
    CHECK(via_prefixed == 4003.0 && via_compat == 4003.0);
    expect_preload(BLASIUS_DENSE_LP64, fake, "");
    expect_provider_field(BLASIUS_DENSE_LP64, "preload", BLASIUS_SOURCE_APPLICATION);
    /* Nothing bypasses: compat and prefixed references are settled at link time. */
    expect_bypasses(BLASIUS_DENSE_LP64, NULL, NULL);

    /* ILP64: the `_64` name it has, and Gaps for the routines it lacks. */
    CHECK(symbol(compat, "consumer_ddot64")() == 4103.0);
    expect_preload(BLASIUS_DENSE_ILP64, fake, "_64");
    void (*fn)(void) = NULL;
    CHECK_STATUS(blasius_lookup("LAPACKE_dgesv", BLASIUS_WIDTH_ILP64, &fn), BLASIUS_STATUS_OK);
    double a = 0.0;
    double b = 0.0;
    long long ipiv = 0;
    CHECK(((dgesv64_fn)(void (*)(void))fn)(102, 1, 1, &a, 1, &ipiv, &b, 1) == 100);
    blasius_routine_route route;
    char buf[1024];
    CHECK_STATUS(blasius_get_route("LAPACKE_dgesv", BLASIUS_WIDTH_ILP64, &route, buf, sizeof buf, NULL), BLASIUS_STATUS_OK);
    printf("LAPACKE_dgesv (ilp64): route %d via %s\n", (int)route.route, route.provider);
    CHECK(route.route == BLASIUS_ROUTE_GAP_BASELINE && capi_streq(route.provider, g_a));
    CHECK_STATUS(blasius_get_route("cblas_ddot", BLASIUS_WIDTH_ILP64, &route, buf, sizeof buf, NULL), BLASIUS_STATUS_OK);
    CHECK(route.route == BLASIUS_ROUTE_NATIVE && capi_streq(capi_base(route.provider), fake));
    return 0;
}

/* ------------------------------------------------------------------ refuse */

static int refuse(int argc, char** argv) {
    CHECK(argc == 2);
    const char* how = argv[0];
    const char* fake = capi_base(argv[1]);
    const int ilp64_stated = strcmp(how, "ilp64") == 0;
    baseline_a();
    const blasius_provider_spec spec = preload_spec(NULL);
    if (strcmp(how, "widthless") == 0) {
        /* BLASIUS_DENSE_PROVIDER: the width-less key states no width. */
        setenv("BLASIUS_DENSE_PROVIDER", "preload", 1);
    } else {
        CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ALL, &spec), BLASIUS_STATUS_OK);
    }
    if (ilp64_stated) { CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &spec), BLASIUS_STATUS_OK); }

    /* Never taken as LP64: the LP64 Slot falls back to the Baseline provider. */
    const double lp64 = ddot32();
    printf("lp64: %g\n", lp64);
    CHECK(lp64 == 3.0);
    expect_fell_back(BLASIUS_DENSE_LP64, BLASIUS_STATUS_LIBRARY_NOT_FOUND, "no width is configured");

    const double ilp64 = ddot64();
    printf("ilp64: %g\n", ilp64);
    if (ilp64_stated) {
        CHECK(ilp64 == 5003.0);
        expect_preload(BLASIUS_DENSE_ILP64, fake, "");
    } else {
        CHECK(ilp64 == 3.0);
        /* The width-less key selects nothing at ILP64 (it follows default_width). */
        expect_fell_back(BLASIUS_DENSE_ILP64, BLASIUS_STATUS_LIBRARY_NOT_FOUND,
                         strcmp(how, "widthless") == 0 ? NULL : "no width is configured");
    }
    return 0;
}

/* ------------------------------------------------------------ fallthrough */

static int fallthrough(int argc, char** argv) {
    CHECK(argc == 2);
    const int with_global = strcmp(argv[0], "named,global") == 0;
    const char* global_fake = argv[1];
    baseline_a();
    CHECK_STATUS(blasius_set_preload(BLASIUS_PRELOAD_NAMED | (with_global ? BLASIUS_PRELOAD_GLOBAL : 0)), BLASIUS_STATUS_OK);
    const blasius_provider_spec lp64 = preload_spec(NULL);
    const blasius_provider_spec ilp64 = preload_spec("_64");
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &lp64), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &ilp64), BLASIUS_STATUS_OK);
    /* In global scope, not preloaded: only `global` can find it. */
    (void)open_or_die(global_fake, RTLD_NOW | RTLD_GLOBAL);

    /* LP64: the named preload wins the whole width. */
    CHECK(ddot32() == 4003.0);
    const char* preloaded = getenv(PRELOAD_VAR);
    CHECK(preloaded != NULL);
    expect_preload(BLASIUS_DENSE_LP64, capi_base(preloaded), "");

    /* ILP64: the preload has no `_64` names, so `named` yields nothing. */
    const double got = ddot64();
    printf("ilp64: %g\n", got);
    if (with_global) {
        CHECK(got == 7103.0);
        expect_preload(BLASIUS_DENSE_ILP64, capi_base(global_fake), "_64");
    } else {
        CHECK(got == 3.0);
        expect_fell_back(BLASIUS_DENSE_ILP64, BLASIUS_STATUS_LIBRARY_NOT_FOUND, "no preloaded object serves ilp64");
    }
    return 0;
}

/* ----------------------------------------------------------------- preset */

static int preset(int argc, char** argv) {
    CHECK(argc == 2);
    const int ilp64_object = strcmp(argv[0], "ilp64") == 0;
    const char* fake = capi_base(argv[1]);
    baseline_a();
    /* Both widths, no width stated: only the preset can give one. */
    const blasius_provider_spec spec = preload_spec(NULL);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ALL, &spec), BLASIUS_STATUS_OK);

    const double lp64 = ddot32();
    const double ilp64 = ddot64();
    printf("lp64: %g, ilp64: %g\n", lp64, ilp64);
    if (ilp64_object) {
        /* libopenblas64_.so.0 is an ILP64 object, plain names and all: never LP64. */
        CHECK(lp64 == 3.0 && ilp64 == 8003.0);
        expect_fell_back(BLASIUS_DENSE_LP64, BLASIUS_STATUS_LIBRARY_NOT_FOUND, "no lp64 names");
        expect_preload(BLASIUS_DENSE_ILP64, fake, "");
    } else {
        /* libopenblas.so.0 is an LP64 object. */
        CHECK(lp64 == 6003.0 && ilp64 == 3.0);
        expect_preload(BLASIUS_DENSE_LP64, fake, "");
        expect_fell_back(BLASIUS_DENSE_ILP64, BLASIUS_STATUS_LIBRARY_NOT_FOUND, "no ilp64 names");
    }
    return 0;
}

/* ------------------------------------------------------------- global_own */

static int global_own(int argc, char** argv) {
    CHECK(argc == 2);
    const int preloaded = strcmp(argv[0], "preloaded") == 0;
    baseline_a();
    CHECK_STATUS(blasius_set_preload(BLASIUS_PRELOAD_GLOBAL), BLASIUS_STATUS_OK);
    const blasius_provider_spec lp64 = preload_spec(NULL);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &lp64), BLASIUS_STATUS_OK);
    /* libblasius_override is linked: its cblas_ddot is in global scope. */
    CHECK(dlsym(RTLD_DEFAULT, "cblas_ddot") != NULL);

    const double got = ddot32();
    printf("lp64: %g\n", got);
    if (preloaded) {
        /* The preload comes first in global scope. */
        CHECK(got == 4003.0);
        expect_preload(BLASIUS_DENSE_LP64, capi_base(argv[1]), "");
    } else {
        /* Only BLASius's own forwarder defines it: skipped, never called. */
        CHECK(got == 3.0);
        expect_fell_back(BLASIUS_DENSE_LP64, BLASIUS_STATUS_LIBRARY_NOT_FOUND, "BLASius's own");
    }
    return 0;
}

/* -------------------------------------------------------------------- off */

/* Lines of `text` that hold `needle`. */
static int count_lines(const char* text, const char* needle) {
    int n = 0;
    for (const char* line = text; line != NULL && *line != '\0';) {
        const char* end = strchr(line, '\n');
        const size_t len = end != NULL ? (size_t)(end - line) : strlen(line);
        char* copy = strndup(line, len);
        CHECK(copy != NULL);
        if (strstr(copy, needle) != NULL) { ++n; }
        free(copy);
        line = end != NULL ? end + 1 : NULL;
    }
    return n;
}

static int off(int argc, char** argv) {
    CHECK(argc == 3);
    const int source_none = strcmp(argv[0], "none") == 0;
    const char* consumer = argv[1];
    const char* fake = capi_base(argv[2]);
    baseline_a();
    const blasius_provider_spec a32 = fixture(g_a, 0);
    const blasius_provider_spec a64 = fixture(g_a, 1);
    const blasius_provider_spec b32 = fixture(g_b, 0);
    if (source_none) {
        const blasius_provider_spec lp64 = preload_spec(NULL);
        CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &lp64), BLASIUS_STATUS_OK);
        CHECK_STATUS(blasius_set_preload(BLASIUS_PRELOAD_NONE), BLASIUS_STATUS_OK);
    } else {
        CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a32), BLASIUS_STATUS_OK);
    }
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &a64), BLASIUS_STATUS_OK);
    void* h = open_or_die(consumer, RTLD_NOW | RTLD_LOCAL);

    /* Capture what BLASius logs from here on. */
    fflush(stderr);
    FILE* log = tmpfile();
    CHECK(log != NULL);
    const int saved = dup(STDERR_FILENO);
    CHECK(saved >= 0 && dup2(fileno(log), STDERR_FILENO) >= 0);

    blasius_slot_status loaded[4];
    size_t n_loaded = 0;
    const blasius_status load_status = blasius_load_all(loaded, 4, &n_loaded);
    const double lp64 = ddot32();
    const double ilp64 = ddot64();
    const blasius_status swap_b = blasius_set_provider(BLASIUS_DENSE_LP64, &b32);
    const blasius_status swap_a = blasius_set_provider(BLASIUS_DENSE_LP64, &a32);

    fflush(stderr);
    CHECK(dup2(saved, STDERR_FILENO) >= 0);
    close(saved);
    CHECK(fseek(log, 0, SEEK_END) == 0);
    const long size = ftell(log);
    CHECK(size >= 0 && fseek(log, 0, SEEK_SET) == 0);
    char* text = calloc((size_t)size + 1, 1);
    CHECK(text != NULL && fread(text, 1, (size_t)size, log) == (size_t)size);
    fclose(log);
    fprintf(stderr, "---- captured log\n%s---- end\n", text);

    (void)load_status;
    CHECK(lp64 == 3.0 && ilp64 == 3.0);
    /* The Swaps publish; the Consumer still bypasses BLASius. */
    CHECK(swap_b == BLASIUS_STATUS_SWAPPED_WITH_BYPASS && swap_a == BLASIUS_STATUS_SWAPPED_WITH_BYPASS);
    /* One Warning, naming the preload. */
    const int warnings = count_lines(text, "dense names, but");
    printf("off-state Warnings: %d\n", warnings);
    CHECK(warnings == 1);
    CHECK(count_lines(text, "blasius[warning]: preloaded") == 1);
    const char* line = strstr(text, "blasius[warning]: preloaded");
    CHECK(line != NULL && strstr(line, fake) != NULL);
    CHECK(strstr(line, source_none ? "preload = none" : "no dense Slot selects the preload source") != NULL);
    free(text);

    /* The scan reports the Consumer bound to it. */
    expect_bypasses(BLASIUS_DENSE_LP64, capi_base(consumer), fake);
    CHECK(symbol(h, "consumer_ddot")() == 4003.0);
    if (source_none) {
        /* The Slot that selected the source fell back. */
        slot_report r;
        slot_info(BLASIUS_DENSE_LP64, &r);
        CHECK(r.info.binding != BLASIUS_BINDING_PRELOAD);
    }
    return 0;
}

/* ------------------------------------------------------------------- swap */

static int swap(int argc, char** argv) {
    CHECK(argc == 2);
    const char* consumer = argv[0];
    const char* fake = capi_base(argv[1]);
    baseline_a();
    const blasius_provider_spec lp64 = preload_spec(NULL);
    const blasius_provider_spec b32 = fixture(g_b, 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &lp64), BLASIUS_STATUS_OK);
    void* h = open_or_die(consumer, RTLD_NOW | RTLD_LOCAL);

    /* First use: the preload is the Active provider, so the Consumer bound to
     * it is no Bypass. */
    CHECK(ddot32() == 4003.0);
    expect_preload(BLASIUS_DENSE_LP64, fake, "");
    expect_bypasses(BLASIUS_DENSE_LP64, NULL, NULL);

    /* Away: an Application override onto another provider Swaps. */
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &b32), BLASIUS_STATUS_SWAPPED_WITH_BYPASS);
    CHECK(ddot32() == 6.0);
    expect_bypasses(BLASIUS_DENSE_LP64, capi_base(consumer), fake);

    /* And back, onto the retained preload table. */
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &lp64), BLASIUS_STATUS_OK);
    CHECK(ddot32() == 4003.0);
    expect_preload(BLASIUS_DENSE_LP64, fake, "");
    expect_bypasses(BLASIUS_DENSE_LP64, NULL, NULL);
    expect_provider_field(BLASIUS_DENSE_LP64, "preload", BLASIUS_SOURCE_APPLICATION);
    slot_report r;
    slot_info(BLASIUS_DENSE_LP64, &r);
    CHECK(r.info.swap_count == 3);
    CHECK(symbol(h, "consumer_ddot")() == 4003.0);
    return 0;
}

/* Each spec would make BLASius call itself: refused, and fixture A still answers. */
static int own(int argc, char** argv) {
    CHECK(argc == 2);
    char link[64];
    snprintf(link, sizeof link, "./libown_alias_%ld.so", (long)getpid());
    CHECK(symlink(argv[1], link) == 0);
    char alias[4096];
    CHECK(realpath(".", alias) != NULL && strlen(alias) + sizeof link < sizeof alias);
    strcat(alias, link + 1);

    const blasius_provider_spec a = fixture(g_a, 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK(ddot32() == 3.0); /* resolves the Slot, so that each choice below is a Swap */
    const blasius_provider_spec specs[] = {
        {.path = argv[1]},
        {.path = alias},
        {.path = argv[0], .prefix = "blasius_"},
    };
    for (size_t i = 0; i < sizeof specs / sizeof specs[0]; ++i) {
        CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &specs[i]), BLASIUS_STATUS_UNSUPPORTED);
        CHECK(ddot32() == 3.0);
        slot_report r;
        slot_info(BLASIUS_DENSE_LP64, &r);
        CHECK(capi_streq(r.info.library_path, g_a));
        CHECK(r.info.last_failure != NULL && strstr(r.info.last_failure, "BLASius's own") != NULL);
    }
    CHECK(unlink(link) == 0);
    return 0;
}

static int own_config(int argc, char** argv) {
    CHECK(argc == 1);
    CHECK(setenv("BLASIUS_DENSE_LP64_PROVIDER", argv[0], 1) == 0);
    baseline_a();
    CHECK(ddot32() == 3.0);
    expect_fell_back(BLASIUS_DENSE_LP64, BLASIUS_STATUS_UNSUPPORTED, "BLASius's own");
    return 0;
}

int main(int argc, char** argv) {
    capi_clean_environment();
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc < 4) {
        fprintf(stderr, "usage: %s <scenario> <fixture A> <fixture B> [args...]\n", argv[0]);
        return 2;
    }
    g_a = argv[2];
    g_b = argv[3];
    const char* scenario = argv[1];
    printf("%s=%s\n", PRELOAD_VAR, getenv(PRELOAD_VAR) != NULL ? getenv(PRELOAD_VAR) : "");
    int rc = 2;
    if (strcmp(scenario, "serve") == 0) { rc = serve(argc - 4, argv + 4); }
    if (strcmp(scenario, "refuse") == 0) { rc = refuse(argc - 4, argv + 4); }
    if (strcmp(scenario, "fallthrough") == 0) { rc = fallthrough(argc - 4, argv + 4); }
    if (strcmp(scenario, "preset") == 0) { rc = preset(argc - 4, argv + 4); }
    if (strcmp(scenario, "global_own") == 0) { rc = global_own(argc - 4, argv + 4); }
    if (strcmp(scenario, "off") == 0) { rc = off(argc - 4, argv + 4); }
    if (strcmp(scenario, "swap") == 0) { rc = swap(argc - 4, argv + 4); }
    if (strcmp(scenario, "own") == 0) { rc = own(argc - 4, argv + 4); }
    if (strcmp(scenario, "own_config") == 0) { rc = own_config(argc - 4, argv + 4); }
    if (rc == 0) { printf("ok\n"); }
    return rc;
}
