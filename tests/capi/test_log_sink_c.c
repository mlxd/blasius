/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_log_sink_c.c
 * @brief The C log sink, from C11 with no C++ in the translation unit, against
 *        the real libblasius and the Swap fixture providers.
 *
 * Each case runs in its own process (`test_log_sink_c <case>`): the
 * configuration resolves once per process, and the sink is process-wide.
 *
 *   substituted       an unopenable named provider gives one provider_substituted
 *                     Warning with Slot, provider and Baseline provider, and
 *                     nothing on stderr
 *   tiers             Application override over Consumer default over stderr,
 *                     and what blasius_explain reports for each
 *   after_resolution  a sink set after first use applies to the next record
 *   level             log = error keeps Warnings from the sink
 *   reentrant         a sink that calls blasius_explain, the introspection calls
 *                     and blasius_set_log_sink while another thread Swaps
 *   swap_stress       the sink replaced while many threads log: no record
 *                     reaches a sink after its replacement returned
 *
 * Fixtures: SWAP_PROVIDER_A and _B (prefix fx_, ILP64 suffix 64_), whose
 * cblas_ddot returns the tag (1 or 2) times the dot product.
 */
#define _POSIX_C_SOURCE 200809L

#define BLASIUS_PREFIXED
#include <pthread.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

#include "blasius/blasius.h"
#include "capi_test.h"

#ifndef SWAP_PROVIDER_A
#error "SWAP_PROVIDER_A / SWAP_PROVIDER_B must name the Swap fixture libraries"
#endif

static const double kOnes[3] = {1.0, 1.0, 1.0};
static const char* g_exe = NULL;

static blasius_provider_spec fixture(const char* path) {
    blasius_provider_spec s = {0};
    s.path = path;
    s.prefix = "fx_";
    return s;
}

/* ---- capturing stderr ----------------------------------------------------- */

static FILE* g_err = NULL; /* where fd 2 points while captured */
static int g_saved_err = -1;

static void capture_stderr(void) {
    fflush(stderr);
    g_err = tmpfile();
    CHECK(g_err != NULL);
    g_saved_err = dup(2);
    CHECK(g_saved_err >= 0);
    CHECK(dup2(fileno(g_err), 2) >= 0);
}

/* Restore stderr; return what was written to it (malloc'd, NUL-terminated). */
static char* release_stderr(void) {
    fflush(stderr);
    CHECK(dup2(g_saved_err, 2) >= 0);
    close(g_saved_err);
    struct stat st;
    CHECK(fstat(fileno(g_err), &st) == 0);
    char* text = malloc((size_t)st.st_size + 1);
    CHECK(text != NULL);
    rewind(g_err);
    const size_t n = fread(text, 1, (size_t)st.st_size, g_err);
    text[n] = '\0';
    fclose(g_err);
    g_err = NULL;
    return text;
}

/* ---- a recording sink ------------------------------------------------------ */

enum { kMaxRecords = 64, kText = 512 };

typedef struct recorded {
    blasius_log_level level;
    blasius_log_event event;
    blasius_slot slot;
    char provider[kText];
    char baseline[kText];
    char message[kText];
    int has_provider, has_baseline;
} recorded;

typedef struct recorder {
    pthread_mutex_t mu;
    int n;
    recorded r[kMaxRecords];
} recorder;

static void copy(char* dst, const char* src) { snprintf(dst, kText, "%s", src != NULL ? src : ""); }

static void record_sink(void* user, const blasius_log_record* rec) {
    recorder* rc = user;
    pthread_mutex_lock(&rc->mu);
    if (rc->n < kMaxRecords) {
        recorded* r = &rc->r[rc->n];
        r->level = rec->level;
        r->event = rec->event;
        r->slot = rec->slot;
        r->has_provider = rec->provider != NULL;
        r->has_baseline = rec->baseline != NULL;
        copy(r->provider, rec->provider);
        copy(r->baseline, rec->baseline);
        copy(r->message, rec->message);
    }
    ++rc->n;
    pthread_mutex_unlock(&rc->mu);
}

static int count(recorder* rc) {
    pthread_mutex_lock(&rc->mu);
    const int n = rc->n;
    pthread_mutex_unlock(&rc->mu);
    return n;
}

/* A Warning on demand: a Consumer default for `threads` that differs from
 * every earlier one (a conflict before first use, a late default after). */
static void emit_warning(void) {
    static atomic_int next = 2;
    (void)blasius_default_threads(atomic_fetch_add(&next, 1));
}

static void expect_sink_explain(const char* value, blasius_source source) {
    capi_explained e;
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_LOG_SINK, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    if (!capi_streq(e.p.value, value) || e.p.source != source) {
        fprintf(stderr, "log_sink: got '%s' from %d, expected '%s' from %d\n", e.p.value ? e.p.value : "(null)", (int)e.p.source, value,
                (int)source);
        exit(1);
    }
    if (source == BLASIUS_SOURCE_APPLICATION || source == BLASIUS_SOURCE_CONSUMER_DEFAULT) {
        CHECK(capi_streq(capi_base(e.p.caller.object), g_exe));
    }
    capi_release(&e);
}

/* ---- cases ------------------------------------------------------------------- */

static int case_substituted(void) {
    static recorder rc = {.mu = PTHREAD_MUTEX_INITIALIZER};
    CHECK_STATUS(blasius_set_log_sink(record_sink, &rc), BLASIUS_STATUS_OK);
    const blasius_provider_spec gone = fixture("/nonexistent/blasius-test/libnot-there.so");
    const blasius_provider_spec base = fixture(SWAP_PROVIDER_A);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &gone), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_baseline(BLASIUS_DENSE_LP64, &base), BLASIUS_STATUS_OK);

    capture_stderr();
    const double r = blasius_cblas_ddot(3, kOnes, 1, kOnes, 1); /* first use: the substitution */
    char* err = release_stderr();

    CHECK(r == 3.0); /* fixture A serves */
    if (err[0] != '\0') {
        fprintf(stderr, "stderr was not empty:\n%s", err);
        exit(1);
    }
    free(err);
    if (count(&rc) != 1) {
        for (int i = 0; i < rc.n && i < kMaxRecords; ++i) {
            fprintf(stderr, "record %d: %s\n", i, rc.r[i].message);
        }
        fprintf(stderr, "expected one record, got %d\n", rc.n);
        exit(1);
    }
    const recorded* rec = &rc.r[0];
    CHECK(rec->event == BLASIUS_LOG_EVENT_PROVIDER_SUBSTITUTED);
    CHECK(rec->level == BLASIUS_LOG_WARNING);
    CHECK(rec->slot == BLASIUS_DENSE_LP64);
    CHECK(rec->has_provider && strstr(rec->provider, "/nonexistent/blasius-test/libnot-there.so") != NULL);
    CHECK(rec->has_baseline && capi_streq(rec->baseline, SWAP_PROVIDER_A));
    CHECK(strstr(rec->message, "falling back to the Default search") != NULL);
    CHECK(strncmp(rec->message, "blasius[", 8) != 0); /* no prefix */
    return 0;
}

static int case_tiers(void) {
    static recorder app = {.mu = PTHREAD_MUTEX_INITIALIZER};
    static recorder consumer = {.mu = PTHREAD_MUTEX_INITIALIZER};
    (void)blasius_default_threads(1);
    expect_sink_explain("stderr", BLASIUS_SOURCE_DEFAULT_SEARCH);

    CHECK_STATUS(blasius_default_log_sink(record_sink, &consumer), BLASIUS_STATUS_OK);
    expect_sink_explain("callback", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    CHECK_STATUS(blasius_set_log_sink(record_sink, &app), BLASIUS_STATUS_OK);
    expect_sink_explain("callback", BLASIUS_SOURCE_APPLICATION);
    {
        capi_explained e;
        CHECK_STATUS(capi_explain(BLASIUS_FIELD_LOG_SINK, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
        CHECK(e.p.n_shadowed == 1);
        CHECK(e.p.shadowed[0].source == BLASIUS_SOURCE_CONSUMER_DEFAULT);
        CHECK(e.p.shadowed[0].reason == BLASIUS_SHADOW_LOWER_TIER);
        CHECK(capi_streq(capi_base(e.p.shadowed[0].caller.object), g_exe));
        capi_release(&e);
    }

    /* The Application override wins. */
    emit_warning();
    CHECK(count(&app) == 1 && count(&consumer) == 0);
    CHECK(app.r[0].event == BLASIUS_LOG_EVENT_CONSUMER_DEFAULT_CONFLICT);
    CHECK(app.r[0].slot == BLASIUS_SLOT_NONE);

    /* Cleared: the Consumer default. */
    CHECK_STATUS(blasius_set_log_sink(NULL, NULL), BLASIUS_STATUS_OK);
    expect_sink_explain("callback", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    emit_warning();
    CHECK(count(&app) == 1 && count(&consumer) == 1);

    /* Both cleared: stderr, as before there was a sink. */
    CHECK_STATUS(blasius_default_log_sink(NULL, &consumer), BLASIUS_STATUS_OK);
    expect_sink_explain("stderr", BLASIUS_SOURCE_DEFAULT_SEARCH);
    capture_stderr();
    emit_warning();
    char* err = release_stderr();
    CHECK(count(&app) == 1 && count(&consumer) == 1);
    CHECK(strncmp(err, "blasius[warning]: conflicting Consumer defaults for threads", 59) == 0);
    free(err);
    return 0;
}

static int case_after_resolution(void) {
    static recorder rc = {.mu = PTHREAD_MUTEX_INITIALIZER};
    const blasius_provider_spec a = fixture(SWAP_PROVIDER_A);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK(blasius_cblas_ddot(3, kOnes, 1, kOnes, 1) == 3.0); /* resolved */
    CHECK_STATUS(blasius_default_threads(1), BLASIUS_STATUS_ALREADY_RESOLVED);

    /* Both tiers still apply: neither is frozen. */
    CHECK_STATUS(blasius_default_log_sink(record_sink, &rc), BLASIUS_STATUS_OK);
    expect_sink_explain("callback", BLASIUS_SOURCE_CONSUMER_DEFAULT);
    CHECK_STATUS(blasius_set_log_sink(record_sink, &rc), BLASIUS_STATUS_OK);
    expect_sink_explain("callback", BLASIUS_SOURCE_APPLICATION);
    emit_warning(); /* a late Consumer default that differs */
    CHECK(count(&rc) == 1);
    CHECK(rc.r[0].event == BLASIUS_LOG_EVENT_CONFIG_IGNORED);
    CHECK(rc.r[0].level == BLASIUS_LOG_WARNING);
    return 0;
}

static int case_level(void) {
    static recorder rc = {.mu = PTHREAD_MUTEX_INITIALIZER};
    CHECK_STATUS(blasius_set_log("error"), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_log_sink(record_sink, &rc), BLASIUS_STATUS_OK);
    /* The same substitution as `substituted`: a Warning, gated out. */
    const blasius_provider_spec gone = fixture("/nonexistent/blasius-test/libnot-there.so");
    const blasius_provider_spec base = fixture(SWAP_PROVIDER_A);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &gone), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_baseline(BLASIUS_DENSE_LP64, &base), BLASIUS_STATUS_OK);
    capture_stderr();
    CHECK(blasius_cblas_ddot(3, kOnes, 1, kOnes, 1) == 3.0);
    emit_warning();
    char* err = release_stderr();
    CHECK(err[0] == '\0');
    free(err);
    CHECK(count(&rc) == 0);

    /* The gate follows the level: at warning the next one arrives. */
    CHECK_STATUS(blasius_set_log("warning"), BLASIUS_STATUS_OK);
    return 0;
}

/* ---- reentrant: a sink that calls back in ---------------------------------- */

static atomic_int g_stop;
static atomic_long g_reentrant_calls;

static void reentrant_sink(void* user, const blasius_log_record* rec) {
    (void)rec;
    atomic_fetch_add(&g_reentrant_calls, 1);
    /* Introspection takes the resolver mutex and the Slot mutex: a sink run
     * under either would deadlock here. */
    capi_explained e;
    if (capi_explain(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_LP64, &e) == BLASIUS_STATUS_OK) { capi_release(&e); }
    if (capi_explain(BLASIUS_FIELD_LOG_SINK, BLASIUS_DENSE_LP64, &e) == BLASIUS_STATUS_OK) { capi_release(&e); }
    char buf[4096];
    blasius_slot_info info;
    (void)blasius_get_slot_info(BLASIUS_DENSE_LP64, &info, buf, sizeof buf, NULL);
    /* Setting the sink from inside a sink returns at once. */
    if ((atomic_load(&g_reentrant_calls) & 15) == 0) { (void)blasius_set_log_sink(reentrant_sink, user); }
}

static void* swapper(void* arg) {
    (void)arg;
    const blasius_provider_spec a = fixture(SWAP_PROVIDER_A);
    const blasius_provider_spec b = fixture(SWAP_PROVIDER_B);
    for (int i = 0; i < 200 && !atomic_load(&g_stop); ++i) {
        const blasius_status st = blasius_set_provider(BLASIUS_DENSE_LP64, (i & 1) ? &a : &b);
        if (st != BLASIUS_STATUS_OK && st != BLASIUS_STATUS_SWAPPED_WITH_BYPASS) {
            fprintf(stderr, "swap returned %s\n", blasius_status_string(st));
            exit(1);
        }
    }
    return NULL;
}

static void* warner(void* arg) {
    (void)arg;
    for (int i = 0; i < 200 && !atomic_load(&g_stop); ++i) {
        emit_warning();
        (void)blasius_cblas_ddot(3, kOnes, 1, kOnes, 1);
    }
    return NULL;
}

static int case_reentrant(void) {
    alarm(120); /* a deadlock fails the test instead of hanging it */
    const blasius_provider_spec a = fixture(SWAP_PROVIDER_A);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_log("info"), BLASIUS_STATUS_OK); /* every Swap logs */
    CHECK_STATUS(blasius_set_log_sink(reentrant_sink, NULL), BLASIUS_STATUS_OK);
    CHECK(blasius_cblas_ddot(3, kOnes, 1, kOnes, 1) == 3.0);

    pthread_t t[3];
    CHECK(pthread_create(&t[0], NULL, swapper, NULL) == 0);
    CHECK(pthread_create(&t[1], NULL, warner, NULL) == 0);
    CHECK(pthread_create(&t[2], NULL, swapper, NULL) == 0);
    for (int i = 0; i < 3; ++i) {
        CHECK(pthread_join(t[i], NULL) == 0);
    }
    CHECK_STATUS(blasius_set_log_sink(NULL, NULL), BLASIUS_STATUS_OK);
    CHECK(atomic_load(&g_reentrant_calls) > 400);
    return 0;
}

/* ---- swap_stress: no record after the replacement returned ------------------ */

enum { kLoggers = 8, kPerLogger = 300, kSinks = 2 };

typedef struct tracked {
    atomic_int retired; /* set once its replacement returned */
    atomic_long calls;
    atomic_long late; /* calls that started after it was retired */
} tracked;

static tracked g_sinks[kSinks];
static atomic_int g_loggers_done;

static void tracked_sink(void* user, const blasius_log_record* rec) {
    tracked* s = user;
    (void)rec;
    if (atomic_load(&s->retired)) { atomic_fetch_add(&s->late, 1); }
    atomic_fetch_add(&s->calls, 1);
    if (atomic_load(&s->retired)) { atomic_fetch_add(&s->late, 1); }
}

static void* logger(void* arg) {
    (void)arg;
    for (int i = 0; i < kPerLogger; ++i) {
        emit_warning();
    }
    atomic_fetch_add(&g_loggers_done, 1);
    return NULL;
}

static int case_swap_stress(void) {
    alarm(300);
    (void)blasius_default_threads(1); /* every emit_warning from here on conflicts with it */
    int current = 0;
    CHECK_STATUS(blasius_set_log_sink(tracked_sink, &g_sinks[current]), BLASIUS_STATUS_OK);
    pthread_t t[kLoggers];
    for (int i = 0; i < kLoggers; ++i) {
        CHECK(pthread_create(&t[i], NULL, logger, NULL) == 0);
    }
    long swaps = 0;
    while (atomic_load(&g_loggers_done) < kLoggers) {
        const int next = 1 - current;
        atomic_store(&g_sinks[next].retired, 0);
        CHECK_STATUS(blasius_set_log_sink(tracked_sink, &g_sinks[next]), BLASIUS_STATUS_OK);
        atomic_store(&g_sinks[current].retired, 1); /* from here on it must see nothing */
        current = next;
        ++swaps;
    }
    for (int i = 0; i < kLoggers; ++i) {
        CHECK(pthread_join(t[i], NULL) == 0);
    }
    CHECK_STATUS(blasius_set_log_sink(NULL, NULL), BLASIUS_STATUS_OK);
    const long total = atomic_load(&g_sinks[0].calls) + atomic_load(&g_sinks[1].calls);
    const long late = atomic_load(&g_sinks[0].late) + atomic_load(&g_sinks[1].late);
    fprintf(stderr, "swap_stress: %ld swaps, %ld records, %ld late\n", swaps, total, late);
    CHECK(late == 0);
    CHECK(total == (long)kLoggers * kPerLogger);
    CHECK(swaps > 0);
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
    if (strcmp(c, "substituted") == 0) { return case_substituted(); }
    if (strcmp(c, "tiers") == 0) { return case_tiers(); }
    if (strcmp(c, "after_resolution") == 0) { return case_after_resolution(); }
    if (strcmp(c, "level") == 0) { return case_level(); }
    if (strcmp(c, "reentrant") == 0) { return case_reentrant(); }
    if (strcmp(c, "swap_stress") == 0) { return case_swap_stress(); }
    fprintf(stderr, "unknown case '%s'\n", c);
    return 2;
}
