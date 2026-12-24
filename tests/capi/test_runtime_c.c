/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_runtime_c.c
 * @brief The run-time C ABI: introspection, the three lookups, coverage, the
 *        eager load, the thread endpoint and the reserved LAPACKE info band, from C11 with no C++ in the translation unit, against
 *        the real libblasius.
 *
 * Each case runs in its own process (`test_runtime_c <case>`): a Slot resolves
 * once per process.
 *
 * Fixtures:
 *   SWAP_PROVIDER_A, _B  prefix fx_, ILP64 suffix 64_; cblas_ddot returns the
 *                        tag (1 or 2) times the dot product; a plain-named
 *                        openblas_get_num_threads returns 1000 + tag.
 *   COVERAGE_PROVIDER    prefix fxc_, LP64: every dense routine but
 *                        cblas_drotmg and LAPACKE_dgesv; no thread control.
 *   GAP_BASELINE_LIB     prefix fxb_: serves cblas_drotmg and LAPACKE_dgesv.
 *
 * BUILD_INFO_LAPACKE_ADAPTER and BUILD_INFO_ADAPTER_PIN_SLOTS are what
 * blasius_get_build_info should report for this build's CMake configuration.
 * TEST_SHIPPED_BASELINE is 0 for a build with BLASIUS_BASELINE_LINK=none.
 */
#define _POSIX_C_SOURCE 200809L

#define BLASIUS_PREFIXED
#include <stdint.h>

#include "blasius/blasius.h"
#include "blasius/blasius_sparse.h"
#include "capi_test.h"

#if !defined(SWAP_PROVIDER_A) || !defined(COVERAGE_PROVIDER) || !defined(GAP_BASELINE_LIB)
#error "SWAP_PROVIDER_A/_B, COVERAGE_PROVIDER and GAP_BASELINE_LIB must name the fixture libraries"
#endif
#if !defined(BUILD_INFO_LAPACKE_ADAPTER) || !defined(BUILD_INFO_ADAPTER_PIN_SLOTS)
#error "BUILD_INFO_LAPACKE_ADAPTER and BUILD_INFO_ADAPTER_PIN_SLOTS must state the build's configuration"
#endif

typedef double (*ddot_fn)(int, const double*, int, const double*, int);
typedef double (*ddot64_fn)(long long, const double*, long long, const double*, long long);
typedef int (*int_fn)(void);

static const double kOnes[3] = {1.0, 1.0, 1.0};

/* Which fixture serves dense LP64: 1 (A), 2 (B), 0 (neither). */
static int lp64_tag(void) {
    const double r = blasius_cblas_ddot(3, kOnes, 1, kOnes, 1);
    return r == 3.0 ? 1 : r == 6.0 ? 2 : 0;
}

static int ilp64_tag(void) {
    const double r = blasius_cblas_ddot_64(3, kOnes, 1, kOnes, 1);
    return r == 3.0 ? 1 : r == 6.0 ? 2 : 0;
}

/* The tag of a looked-up cblas_ddot. */
static int fn_tag(void (*fn)(void)) {
    const double r = ((ddot_fn)fn)(3, kOnes, 1, kOnes, 1);
    return r == 3.0 ? 1 : r == 6.0 ? 2 : 0;
}

static blasius_provider_spec fixture(const char* path, const char* prefix, int ilp64) {
    blasius_provider_spec s = {0};
    s.path = path;
    s.prefix = prefix;
    s.suffix = ilp64 ? "64_" : "";
    return s;
}

static blasius_provider_spec swap_fixture(int tag, int ilp64) {
    return fixture(tag == 1 ? SWAP_PROVIDER_A : SWAP_PROVIDER_B, "fx_", ilp64);
}

/* ---- buffer-owning wrappers --------------------------------------------------- */

typedef struct slot_report {
    blasius_slot_info info;
    void* buf;
} slot_report;

static blasius_status get_slot(blasius_slot slot, slot_report* r) {
    size_t cap = 0;
    r->buf = NULL;
    for (int attempt = 0; attempt < 16; ++attempt) {
        size_t needed = 0;
        const blasius_status st = blasius_get_slot_info(slot, &r->info, r->buf, cap, &needed);
        if (st != BLASIUS_STATUS_BUFFER_TOO_SMALL) { return st; }
        free(r->buf);
        cap = needed;
        r->buf = malloc(cap);
        if (r->buf == NULL) { return BLASIUS_STATUS_INTERNAL_ERROR; }
    }
    return BLASIUS_STATUS_BUFFER_TOO_SMALL;
}

typedef struct coverage_report {
    blasius_coverage c;
    void* buf;
} coverage_report;

static blasius_status get_coverage(blasius_slot slot, coverage_report* r) {
    size_t cap = 0;
    r->buf = NULL;
    for (int attempt = 0; attempt < 16; ++attempt) {
        size_t needed = 0;
        const blasius_status st = blasius_get_coverage(slot, &r->c, r->buf, cap, &needed);
        if (st != BLASIUS_STATUS_BUFFER_TOO_SMALL) { return st; }
        free(r->buf);
        cap = needed;
        r->buf = malloc(cap);
        if (r->buf == NULL) { return BLASIUS_STATUS_INTERNAL_ERROR; }
    }
    return BLASIUS_STATUS_BUFFER_TOO_SMALL;
}

typedef struct route_report {
    blasius_routine_route r;
    char buf[1024];
} route_report;

static blasius_status get_route(const char* routine, blasius_width w, route_report* r) {
    return blasius_get_route(routine, w, &r->r, r->buf, sizeof r->buf, NULL);
}

/* Two reports of a Slot say the same thing. */
static int same_slot(const blasius_slot_info* a, const blasius_slot_info* b) {
    return a->active == b->active && capi_streq(a->provider_name, b->provider_name) && capi_streq(a->library_path, b->library_path) &&
        capi_streq(a->prefix, b->prefix) && capi_streq(a->suffix, b->suffix) && a->binding == b->binding &&
        a->thread_control == b->thread_control && a->backend == b->backend && a->swap_count == b->swap_count &&
        a->last_failure_status == b->last_failure_status && capi_streq(a->last_failure, b->last_failure) &&
        a->isolation.primed == b->isolation.primed && a->isolation.rebound == b->isolation.rebound &&
        a->isolation.initialised == b->isolation.initialised && a->isolation.prepare_ns == b->isolation.prepare_ns;
}

static void print_slot(const char* what, const blasius_slot_info* i) {
    printf("%s: active=%d name=%s path=%s prefix='%s' suffix='%s' binding=%d thread_control=%d backend=%d swaps=%llu "
           "last_failure=%s (%s) isolation{primed=%d rebound=%d initialised=%d prepare_ns>0=%d}\n",
           what, i->active, i->provider_name ? i->provider_name : "(null)", i->library_path ? capi_base(i->library_path) : "(null)",
           i->prefix ? i->prefix : "(null)", i->suffix ? i->suffix : "(null)", (int)i->binding, (int)i->thread_control, (int)i->backend,
           (unsigned long long)i->swap_count, blasius_status_string(i->last_failure_status), i->last_failure ? i->last_failure : "(null)",
           i->isolation.primed, i->isolation.rebound, i->isolation.initialised, i->isolation.prepare_ns > 0);
}

/* ---- introspection --------------------------------------------------------------- */

static int case_introspect(void) {
    slot_report r;
    /* Nothing resolved yet, and asking resolves nothing. */
    const blasius_slot slots[] = {BLASIUS_DENSE_LP64, BLASIUS_DENSE_ILP64, BLASIUS_SPARSE_LP64, BLASIUS_SPARSE_ILP64};
    for (size_t i = 0; i < 4; ++i) {
        CHECK_STATUS(get_slot(slots[i], &r), BLASIUS_STATUS_OK);
        CHECK(r.info.active == 0 && r.info.swap_count == 0 && r.info.provider_name == NULL && r.info.library_path == NULL);
        CHECK(r.info.prefix == NULL && r.info.binding == BLASIUS_BINDING_UNSET && r.info.backend == BLASIUS_BACKEND_UNSET);
        CHECK(r.info.last_failure_status == BLASIUS_STATUS_OK && r.info.last_failure == NULL);
        free(r.buf);
    }

    /* The fake Active provider: name, path, mangling, Binding mode, Swap counter. */
    const blasius_provider_spec a = swap_fixture(1, 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK(lp64_tag() == 1);
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &r), BLASIUS_STATUS_OK);
    print_slot("dense lp64 after first call", &r.info);
    CHECK(r.info.active == 1);
    CHECK(capi_streq(r.info.provider_name, capi_base(SWAP_PROVIDER_A)));
    CHECK(capi_streq(r.info.library_path, SWAP_PROVIDER_A));
    CHECK(capi_streq(r.info.prefix, "fx_") && capi_streq(r.info.suffix, ""));
    CHECK(r.info.binding == BLASIUS_BINDING_RUNTIME_LOAD);
    CHECK(r.info.thread_control == BLASIUS_THREAD_CONTROL_OPENBLAS && r.info.control_kind == BLASIUS_THREAD_CONTROL_KIND_COUNT &&
          r.info.serving_runtime == NULL);
    CHECK(r.info.backend == BLASIUS_BACKEND_CPU);
    CHECK(r.info.swap_count == 1);
    CHECK(r.info.last_failure_status == BLASIUS_STATUS_OK && r.info.last_failure == NULL);
    CHECK(r.info.isolation.prepare_ns > 0);
    free(r.buf);

    /* A Swap to B moves the counter. */
    const blasius_provider_spec b = swap_fixture(2, 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &b), BLASIUS_STATUS_OK);
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &r), BLASIUS_STATUS_OK);
    CHECK(capi_streq(r.info.library_path, SWAP_PROVIDER_B) && r.info.swap_count == 2);
    free(r.buf);

    /* A failed Swap: the last failure's status and reason; B keeps serving. */
    const blasius_provider_spec missing = fixture("/nonexistent/libblasius_no_such_provider.so", "fx_", 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &missing), BLASIUS_STATUS_LIBRARY_NOT_FOUND);
    slot_report failed;
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &failed), BLASIUS_STATUS_OK);
    print_slot("dense lp64 after a failed Swap", &failed.info);
    CHECK(capi_streq(failed.info.library_path, SWAP_PROVIDER_B) && failed.info.swap_count == 2);
    CHECK(failed.info.last_failure_status == BLASIUS_STATUS_LIBRARY_NOT_FOUND);
    CHECK(failed.info.last_failure != NULL && strstr(failed.info.last_failure, "open") != NULL);
    CHECK(lp64_tag() == 2);

    /* An ILP64 Swap leaves the LP64 report unchanged. */
    const blasius_provider_spec a64 = swap_fixture(1, 1);
    const blasius_provider_spec b64 = swap_fixture(2, 1);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &a64), BLASIUS_STATUS_OK);
    CHECK(ilp64_tag() == 1);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &b64), BLASIUS_STATUS_OK);
    CHECK(ilp64_tag() == 2);
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &r), BLASIUS_STATUS_OK);
    CHECK(same_slot(&r.info, &failed.info));
    free(r.buf);
    CHECK_STATUS(get_slot(BLASIUS_DENSE_ILP64, &r), BLASIUS_STATUS_OK);
    print_slot("dense ilp64 after two Swaps", &r.info);
    CHECK(capi_streq(r.info.library_path, SWAP_PROVIDER_B) && capi_streq(r.info.suffix, "64_") && r.info.swap_count == 2);
    CHECK(r.info.last_failure_status == BLASIUS_STATUS_OK);
    free(r.buf);
    free(failed.buf);

    /* Sparse: what SparseSlotInfo holds, after the Slot's first use. */
    CHECK(capi_streq(blasius_sparse_provider_name(BLASIUS_WIDTH_LP64), "reference"));
    CHECK_STATUS(get_slot(BLASIUS_SPARSE_LP64, &r), BLASIUS_STATUS_OK);
    print_slot("sparse lp64", &r.info);
    CHECK(r.info.active == 1 && capi_streq(r.info.provider_name, "reference") && r.info.library_path == NULL);
    CHECK(r.info.prefix == NULL && r.info.suffix == NULL && r.info.binding == BLASIUS_BINDING_UNSET);
    CHECK(r.info.backend == BLASIUS_BACKEND_CPU && r.info.swap_count == 1);
    free(r.buf);

    /* Invalid input. */
    blasius_slot_info info;
    size_t needed = 9;
    CHECK_STATUS(blasius_get_slot_info(BLASIUS_DENSE_ALL, &info, NULL, 0, &needed), BLASIUS_STATUS_BAD_VALUE);
    CHECK(needed == 0 && info.active == 0);
    CHECK_STATUS(blasius_get_slot_info(BLASIUS_SPARSE_ALL, &info, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_get_slot_info((blasius_slot)6, &info, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_get_slot_info((blasius_slot)-1, &info, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_get_slot_info(BLASIUS_DENSE_LP64, NULL, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);

    /* The buffer protocol: too small reports the size, which works at any alignment. */
    CHECK_STATUS(blasius_get_slot_info(BLASIUS_DENSE_LP64, &info, NULL, 0, &needed), BLASIUS_STATUS_BUFFER_TOO_SMALL);
    CHECK(needed > strlen(SWAP_PROVIDER_B) && info.library_path == NULL && info.active == 0);
    char* raw = malloc(needed + 1);
    CHECK(raw != NULL);
    size_t again = 0;
    CHECK_STATUS(blasius_get_slot_info(BLASIUS_DENSE_LP64, &info, raw, needed - 1, &again), BLASIUS_STATUS_BUFFER_TOO_SMALL);
    CHECK(again == needed);
    for (size_t offset = 0; offset < 2; ++offset) {
        CHECK_STATUS(blasius_get_slot_info(BLASIUS_DENSE_LP64, &info, raw + offset, needed, &again), BLASIUS_STATUS_OK);
        CHECK(again == needed && capi_streq(info.library_path, SWAP_PROVIDER_B));
        CHECK(info.library_path >= raw + offset && info.library_path < raw + offset + needed);
    }
    free(raw);
    return 0;
}

/* ---- spec lookup ------------------------------------------------------------------- */

static int case_lookup(void) {
    /* A fresh process, no call made: the Default search starts from the
     * Baseline provider, here fixture A. */
    const blasius_provider_spec a = swap_fixture(1, 0);
    CHECK_STATUS(blasius_set_baseline(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    slot_report r;
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &r), BLASIUS_STATUS_OK);
    CHECK(r.info.active == 0);
    free(r.buf);

    void (*fn)(void) = NULL;
    CHECK_STATUS(blasius_lookup("cblas_ddot", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_OK);
    CHECK(fn != NULL && fn_tag(fn) == 1);
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &r), BLASIUS_STATUS_OK);
    CHECK(r.info.active == 1 && capi_streq(r.info.library_path, SWAP_PROVIDER_A) && r.info.swap_count == 1);
    free(r.buf);
    capi_explained e;
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(e.p.source == BLASIUS_SOURCE_DEFAULT_SEARCH);
    capi_release(&e);

    /* The pointer keeps calling A after a Swap to B; dispatch follows B. */
    const blasius_provider_spec b = swap_fixture(2, 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &b), BLASIUS_STATUS_OK);
    CHECK(lp64_tag() == 2);
    CHECK(fn_tag(fn) == 1);
    void (*after)(void) = NULL;
    CHECK_STATUS(blasius_lookup("cblas_ddot", BLASIUS_WIDTH_LP64, &after), BLASIUS_STATUS_OK);
    CHECK(fn_tag(after) == 2 && fn_tag(fn) == 1);
    printf("lookup: pointer from before the Swap tags %d, after %d, dispatch %d\n", fn_tag(fn), fn_tag(after), lp64_tag());

    /* A routine neither B nor its Baseline provider (A) serves is Unserved:
     * no pointer, whether or not it has an info return. */
    fn = (void (*)(void))1;
    CHECK_STATUS(blasius_lookup("cblas_dnrm2", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_UNSERVED);
    CHECK(fn == NULL);
    fn = (void (*)(void))1;
    CHECK_STATUS(blasius_lookup("LAPACKE_dgesvxx", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_UNSERVED);
    CHECK(fn == NULL);
    /* A call returns the reserved info, which decodes to the same status, and
     * a lookup after the call still has no pointer to give. */
    double x = 7.0;
    blasius_int ipiv = 7;
    char equed = 'N';
    const blasius_int info =
        blasius_LAPACKE_dgesvxx(102, 'N', 'N', 1, 1, &x, 1, &x, 1, &ipiv, &equed, &x, &x, &x, 1, &x, 1, &x, &x, &x, 1, &x, &x, 0, &x);
    CHECK(info == BLASIUS_LAPACK_INFO_UNSERVED);
    CHECK(blasius_lapack_info_status(info) == BLASIUS_STATUS_UNSERVED);
    CHECK(x == 7.0 && ipiv == 7 && equed == 'N');
    fn = (void (*)(void))1;
    CHECK_STATUS(blasius_lookup("LAPACKE_dgesvxx", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_UNSERVED);
    CHECK(fn == NULL);

    /* ILP64 resolves on its own. */
    const blasius_provider_spec a64 = swap_fixture(1, 1);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &a64), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_lookup("cblas_ddot", BLASIUS_WIDTH_ILP64, &fn), BLASIUS_STATUS_OK);
    CHECK(((ddot64_fn)fn)(3, kOnes, 1, kOnes, 1) == 3.0);

    /* BLASius's own NaN-check pair needs no provider. */
    CHECK_STATUS(blasius_lookup("LAPACKE_get_nancheck", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_OK);
    const int nan = ((int_fn)fn)();
    CHECK(nan == 0 || nan == 1);

    /* Invalid input: only canonical routine names, one width. */
    CHECK_STATUS(blasius_lookup("cblas_ddot_64", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_lookup("openblas_get_num_threads", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_lookup("", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_lookup(NULL, BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_lookup("cblas_ddot", (blasius_width)2, &fn), BLASIUS_STATUS_BAD_VALUE);
    CHECK(fn == NULL);
    CHECK_STATUS(blasius_lookup("cblas_ddot", BLASIUS_WIDTH_LP64, NULL), BLASIUS_STATUS_BAD_VALUE);
    return 0;
}

/* ---- the reserved LAPACKE info band ---------------------------------------------------- */

/* The decode helpers from C (blasius_lapack_info.h): no
 * provider is needed. */
static int case_lapack_info(void) {
    CHECK(BLASIUS_LAPACK_INFO_BASE == -0x42530000);
    CHECK(BLASIUS_LAPACK_INFO_UNSERVED == BLASIUS_LAPACK_INFO_BASE - 1);
    CHECK(blasius_lapack_info_status(BLASIUS_LAPACK_INFO_UNSERVED) == BLASIUS_STATUS_UNSERVED);
    CHECK(blasius_lapack_info_is_blasius(BLASIUS_LAPACK_INFO_UNSERVED) == 1);
    /* An ILP64 return is the same value sign-extended. */
    const int64_t wide = (int64_t)BLASIUS_LAPACK_INFO_UNSERVED;
    CHECK(wide < 0 && ((uint64_t)wide >> 32) == 0xFFFFFFFFu);
    CHECK(blasius_lapack_info_status(wide) == BLASIUS_STATUS_UNSERVED);
    /* Everything outside the band is the routine's own info: ok, not ours. */
    const int64_t others[] = {0,
                              -3,
                              -1010,
                              -1011,
                              5,
                              (int64_t)BLASIUS_LAPACK_INFO_BASE + 1,
                              BLASIUS_LAPACK_INFO_BASE,
                              (int64_t)BLASIUS_LAPACK_INFO_BASE - 0x10001,
                              INT64_MIN,
                              INT64_MAX};
    for (size_t i = 0; i < sizeof others / sizeof others[0]; ++i) {
        CHECK(blasius_lapack_info_status(others[i]) == BLASIUS_STATUS_OK);
        CHECK(blasius_lapack_info_is_blasius(others[i]) == 0);
    }
    /* The whole band is BLASius's, assigned or not. */
    CHECK(blasius_lapack_info_is_blasius((int64_t)BLASIUS_LAPACK_INFO_BASE - 0x10000) == 1);
    CHECK(blasius_lapack_info_status((int64_t)BLASIUS_LAPACK_INFO_BASE - 0x10000) == BLASIUS_STATUS_INTERNAL_ERROR);
    CHECK(strcmp(blasius_status_string(BLASIUS_STATUS_UNSERVED), "unserved") == 0);
    printf("lapack_info: BLASIUS_LAPACK_INFO_UNSERVED = %d\n", (int)BLASIUS_LAPACK_INFO_UNSERVED);
    return 0;
}

/* blasius_lapack_info_classify sorts every info into a kind:
 * 0 ok, > 0 numerical, the band unserved or unknown_blasius, -1010/-1011 out
 * of memory, any other negative value an illegal argument. */
static int case_lapack_info_classify(void) {
    const int64_t base = BLASIUS_LAPACK_INFO_BASE;
    const struct {
        int64_t info;
        blasius_lapack_info_kind kind;
    } cases[] = {
        {0,                            BLASIUS_LAPACK_INFO_KIND_OK              },
        {1,                            BLASIUS_LAPACK_INFO_KIND_NUMERICAL       },
        {17,                           BLASIUS_LAPACK_INFO_KIND_NUMERICAL       }, /* n: a routine-specific index */
        {INT32_MAX,                    BLASIUS_LAPACK_INFO_KIND_NUMERICAL       },
        {INT64_MAX,                    BLASIUS_LAPACK_INFO_KIND_NUMERICAL       },
        {-1,                           BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT},
        {-7,                           BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT},
        {-1009,                        BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT},
        {-1010,                        BLASIUS_LAPACK_INFO_KIND_OUT_OF_MEMORY   },
        {-1011,                        BLASIUS_LAPACK_INFO_KIND_OUT_OF_MEMORY   },
        {-1012,                        BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT},
        {BLASIUS_LAPACK_INFO_UNSERVED, BLASIUS_LAPACK_INFO_KIND_UNSERVED        }, /* the band's top end, BASE - 1 */
        {base - 2,                     BLASIUS_LAPACK_INFO_KIND_UNKNOWN_BLASIUS }, /* in the band, unassigned */
        {base - 0x10000,               BLASIUS_LAPACK_INFO_KIND_UNKNOWN_BLASIUS }, /* the band's bottom end */
        {base,                         BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT}, /* just above the band */
        {base - 0x10001,               BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT}, /* just below the band */
        {INT32_MIN,                    BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT},
        {INT64_MIN,                    BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        const blasius_lapack_info_kind got = blasius_lapack_info_classify(cases[i].info);
        if (got != cases[i].kind) {
            fprintf(stderr, "classify(%lld) = %d, expected %d\n", (long long)cases[i].info, (int)got, (int)cases[i].kind);
            return 1;
        }
    }
    /* An LP64 info widens from int32_t to the same kind, the band value included. */
    const int32_t lp64[] = {0, 3, -4, -1010, -1011, (int32_t)BLASIUS_LAPACK_INFO_UNSERVED, (int32_t)(base - 0x10000), INT32_MIN};
    const blasius_lapack_info_kind lp64_kind[] = {BLASIUS_LAPACK_INFO_KIND_OK,
                                                  BLASIUS_LAPACK_INFO_KIND_NUMERICAL,
                                                  BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT,
                                                  BLASIUS_LAPACK_INFO_KIND_OUT_OF_MEMORY,
                                                  BLASIUS_LAPACK_INFO_KIND_OUT_OF_MEMORY,
                                                  BLASIUS_LAPACK_INFO_KIND_UNSERVED,
                                                  BLASIUS_LAPACK_INFO_KIND_UNKNOWN_BLASIUS,
                                                  BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT};
    for (size_t i = 0; i < sizeof lp64 / sizeof lp64[0]; ++i) {
        CHECK(blasius_lapack_info_classify(lp64[i]) == lp64_kind[i]);
    }
    /* The kinds agree with the band helpers. */
    CHECK(blasius_lapack_info_is_blasius(base - 2) == 1 && blasius_lapack_info_status(base - 2) == BLASIUS_STATUS_INTERNAL_ERROR);
    CHECK(BLASIUS_LAPACK_INFO_KIND_OK == 0);
    printf("lapack_info_classify: %zu values and %zu widened LP64 values\n", sizeof cases / sizeof cases[0], sizeof lp64 / sizeof lp64[0]);
    return 0;
}

/* ---- named lookup ---------------------------------------------------------------------- */

static int case_named(void) {
    const blasius_provider_spec a = swap_fixture(1, 0);
    const blasius_provider_spec b = swap_fixture(2, 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK(lp64_tag() == 1);
    slot_report before;
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &before), BLASIUS_STATUS_OK);

    /* B's entry while A stays Active, and the Swap counter does not move. */
    void (*fn)(void) = NULL;
    CHECK_STATUS(blasius_lookup_named(&b, BLASIUS_WIDTH_LP64, "cblas_ddot", &fn), BLASIUS_STATUS_OK);
    CHECK(fn != NULL && fn_tag(fn) == 2);
    CHECK(lp64_tag() == 1);
    slot_report r;
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &r), BLASIUS_STATUS_OK);
    CHECK(same_slot(&r.info, &before.info) && r.info.swap_count == 1);
    printf("named: B's ddot tags %d; Active still tags %d; swap_count %llu\n", fn_tag(fn), lp64_tag(),
           (unsigned long long)r.info.swap_count);
    free(r.buf);

    /* An unopenable provider: an error, and nothing changes (not even the
     * Slot's last failure: it was no Swap). */
    const blasius_provider_spec missing = fixture("/nonexistent/libblasius_no_such_provider.so", "fx_", 0);
    CHECK_STATUS(blasius_lookup_named(&missing, BLASIUS_WIDTH_LP64, "cblas_ddot", &fn), BLASIUS_STATUS_LIBRARY_NOT_FOUND);
    CHECK(fn == NULL);
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &r), BLASIUS_STATUS_OK);
    CHECK(same_slot(&r.info, &before.info));
    free(r.buf);
    CHECK(lp64_tag() == 1);

    /* A library that opens but does not respond under the stated mangling. */
    const blasius_provider_spec silent = fixture(SWAP_PROVIDER_B, "nope_", 0);
    CHECK_STATUS(blasius_lookup_named(&silent, BLASIUS_WIDTH_LP64, "cblas_ddot", &fn), BLASIUS_STATUS_SYMBOL_NOT_FOUND);

    /* A Swap to the named provider afterwards reuses what it prepared. */
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &b), BLASIUS_STATUS_OK);
    CHECK(lp64_tag() == 2);
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &r), BLASIUS_STATUS_OK);
    CHECK(r.info.swap_count == 2);
    free(r.buf);
    free(before.buf);

    /* ILP64, by the width argument. */
    const blasius_provider_spec b64 = swap_fixture(2, 1);
    CHECK_STATUS(blasius_lookup_named(&b64, BLASIUS_WIDTH_ILP64, "cblas_ddot", &fn), BLASIUS_STATUS_OK);
    CHECK(((ddot64_fn)fn)(3, kOnes, 1, kOnes, 1) == 6.0);

    /* Invalid input. */
    const blasius_provider_spec none = {0};
    CHECK_STATUS(blasius_lookup_named(&none, BLASIUS_WIDTH_LP64, "cblas_ddot", &fn), BLASIUS_STATUS_INCOMPLETE_IDENTITY);
    blasius_provider_spec autow = {0};
    autow.name = "auto";
    CHECK_STATUS(blasius_lookup_named(&autow, BLASIUS_WIDTH_LP64, "cblas_ddot", &fn), BLASIUS_STATUS_UNSUPPORTED);
    CHECK_STATUS(blasius_lookup_named(NULL, BLASIUS_WIDTH_LP64, "cblas_ddot", &fn), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_lookup_named(&b, BLASIUS_WIDTH_LP64, "no_such_routine", &fn), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_lookup_named(&b, (blasius_width)5, "cblas_ddot", &fn), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_lookup_named(&b, BLASIUS_WIDTH_LP64, "cblas_ddot", NULL), BLASIUS_STATUS_BAD_VALUE);
    CHECK(fn == NULL);
    return 0;
}

/* ---- raw lookup ----------------------------------------------------------------------------- */

static int case_raw(void) {
    const blasius_provider_spec a = swap_fixture(1, 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);

    /* Resolves the Slot first, as spec lookup does. */
    void (*fn)(void) = NULL;
    CHECK_STATUS(blasius_lookup_raw("openblas_get_num_threads", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_OK);
    CHECK(fn != NULL && ((int_fn)fn)() == 1001); /* the plain name, verbatim: 1000 + A's tag */
    printf("raw: openblas_get_num_threads() = %d\n", ((int_fn)fn)());

    /* Verbatim: the mangled name is a name like any other. */
    CHECK_STATUS(blasius_lookup_raw("fx_cblas_ddot", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_OK);
    CHECK(fn_tag(fn) == 1);
    CHECK_STATUS(blasius_lookup_raw("cblas_ddot", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_SYMBOL_NOT_FOUND);
    CHECK(fn == NULL);

    /* A missing name is not-found. */
    CHECK_STATUS(blasius_lookup_raw("blasius_no_such_symbol_anywhere", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_SYMBOL_NOT_FOUND);
    CHECK(fn == NULL);

    CHECK_STATUS(blasius_lookup_raw("", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_lookup_raw(NULL, BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_lookup_raw("openblas_get_num_threads", (blasius_width)-1, &fn), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_lookup_raw("openblas_get_num_threads", BLASIUS_WIDTH_LP64, NULL), BLASIUS_STATUS_BAD_VALUE);
    return 0;
}

/* ---- coverage ------------------------------------------------------------------------------------ */

static int case_coverage(void) {
    const blasius_provider_spec cov = fixture(COVERAGE_PROVIDER, "fxc_", 0);
    const blasius_provider_spec base = fixture(GAP_BASELINE_LIB, "fxb_", 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &cov), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_baseline(BLASIUS_DENSE_LP64, &base), BLASIUS_STATUS_OK);

    /* Neither query resolves an empty Slot. */
    coverage_report c;
    route_report rr;
    CHECK_STATUS(get_coverage(BLASIUS_DENSE_LP64, &c), BLASIUS_STATUS_NO_PROVIDER);
    free(c.buf);
    CHECK(c.c.active_provider == NULL && c.c.n_gaps == 0);
    CHECK_STATUS(get_route("cblas_ddot", BLASIUS_WIDTH_LP64, &rr), BLASIUS_STATUS_NO_PROVIDER);

    void (*fn)(void) = NULL;
    CHECK_STATUS(blasius_lookup("cblas_dgemm", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_OK); /* resolves, calls nothing */

    /* Exactly the two routines the fixture lacks, each gap->baseline. */
    CHECK_STATUS(get_coverage(BLASIUS_DENSE_LP64, &c), BLASIUS_STATUS_OK);
    printf("coverage: active %s, baseline %s, %zu routines, %zu native, %zu adapter, %zu gaps:\n", capi_base(c.c.active_provider),
           c.c.baseline_provider ? capi_base(c.c.baseline_provider) : "(null)", c.c.routine_count, c.c.native_count, c.c.adapter_count,
           c.c.n_gaps);
    for (size_t i = 0; i < c.c.n_gaps; ++i) {
        printf("  %s -> route %d, %s\n", c.c.gaps[i].routine, (int)c.c.gaps[i].route,
               c.c.gaps[i].provider ? capi_base(c.c.gaps[i].provider) : "(null)");
    }
    CHECK(capi_streq(c.c.active_provider, COVERAGE_PROVIDER));
    CHECK(capi_streq(c.c.baseline_provider, GAP_BASELINE_LIB));
    CHECK(c.c.n_gaps == 2);
    CHECK(capi_streq(c.c.gaps[0].routine, "cblas_drotmg") && capi_streq(c.c.gaps[1].routine, "LAPACKE_dgesv"));
    for (size_t i = 0; i < 2; ++i) {
        CHECK(c.c.gaps[i].route == BLASIUS_ROUTE_GAP_BASELINE && capi_streq(c.c.gaps[i].provider, GAP_BASELINE_LIB));
    }
    CHECK(c.c.adapter_count == 0 && c.c.native_count + 2 == c.c.routine_count);

    /* The per-routine query agrees. */
    for (size_t i = 0; i < 2; ++i) {
        CHECK_STATUS(get_route(c.c.gaps[i].routine, BLASIUS_WIDTH_LP64, &rr), BLASIUS_STATUS_OK);
        printf("route: %s -> %d, %s\n", rr.r.routine, (int)rr.r.route, capi_base(rr.r.provider));
        CHECK(capi_streq(rr.r.routine, c.c.gaps[i].routine) && rr.r.route == BLASIUS_ROUTE_GAP_BASELINE);
        CHECK(capi_streq(rr.r.provider, GAP_BASELINE_LIB));
    }
    CHECK_STATUS(get_route("cblas_ddot", BLASIUS_WIDTH_LP64, &rr), BLASIUS_STATUS_OK);
    CHECK(rr.r.route == BLASIUS_ROUTE_NATIVE && capi_streq(rr.r.provider, COVERAGE_PROVIDER));
    CHECK_STATUS(get_route("LAPACKE_dgetrf", BLASIUS_WIDTH_LP64, &rr), BLASIUS_STATUS_OK);
    CHECK(rr.r.route == BLASIUS_ROUTE_NATIVE);
    free(c.buf);

    /* The buffer protocol, at any alignment. */
    blasius_coverage out;
    size_t needed = 0;
    CHECK_STATUS(blasius_get_coverage(BLASIUS_DENSE_LP64, &out, NULL, 0, &needed), BLASIUS_STATUS_BUFFER_TOO_SMALL);
    CHECK(needed >= 2 * sizeof(blasius_routine_route) && out.gaps == NULL && out.n_gaps == 0);
    char* raw = malloc(needed + 1);
    CHECK(raw != NULL);
    size_t again = 0;
    CHECK_STATUS(blasius_get_coverage(BLASIUS_DENSE_LP64, &out, raw, needed - 1, &again), BLASIUS_STATUS_BUFFER_TOO_SMALL);
    CHECK(again == needed);
    for (size_t offset = 0; offset < 2; ++offset) {
        CHECK_STATUS(blasius_get_coverage(BLASIUS_DENSE_LP64, &out, raw + offset, needed, &again), BLASIUS_STATUS_OK);
        CHECK(again == needed && out.n_gaps == 2 && ((uintptr_t)out.gaps % sizeof(void*)) == 0);
        CHECK((const char*)out.gaps >= raw + offset && (const char*)(out.gaps + 2) <= raw + offset + needed);
        CHECK(capi_streq(out.gaps[1].routine, "LAPACKE_dgesv"));
    }
    free(raw);
    blasius_routine_route one;
    char small[4];
    CHECK_STATUS(blasius_get_route("cblas_drotmg", BLASIUS_WIDTH_LP64, &one, small, sizeof small, &needed),
                 BLASIUS_STATUS_BUFFER_TOO_SMALL);
    CHECK(needed == strlen("cblas_drotmg") + 1 + strlen(GAP_BASELINE_LIB) + 1 && one.routine == NULL);

    /* Invalid input. */
    CHECK_STATUS(blasius_get_coverage(BLASIUS_SPARSE_LP64, &out, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_get_coverage(BLASIUS_DENSE_ALL, &out, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_get_coverage(BLASIUS_DENSE_LP64, NULL, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_get_coverage(BLASIUS_DENSE_ILP64, &out, NULL, 0, NULL), BLASIUS_STATUS_NO_PROVIDER);
    CHECK_STATUS(get_route("LAPACKE_set_nancheck", BLASIUS_WIDTH_LP64, &rr), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(get_route("no_such_routine", BLASIUS_WIDTH_LP64, &rr), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(get_route(NULL, BLASIUS_WIDTH_LP64, &rr), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(get_route("cblas_ddot", (blasius_width)3, &rr), BLASIUS_STATUS_BAD_VALUE);
    CHECK_STATUS(blasius_get_route("cblas_ddot", BLASIUS_WIDTH_LP64, NULL, NULL, 0, NULL), BLASIUS_STATUS_BAD_VALUE);
    return 0;
}

/* ---- build info --------------------------------------------------------------------------------------- */

/* The slots assigned so far at LP64 and ILP64, or -1 when the call fails. */
static int pin_used(blasius_width w) {
    blasius_build_info b;
    return blasius_get_build_info(&b) == BLASIUS_STATUS_OK ? b.adapter_pin_slots_used[w] : -1;
}

/* blasius_get_build_info reports the build's CMake configuration,
 * before any lookup and with no Slot resolved. */
static int case_build_info(void) {
    CHECK_STATUS(blasius_get_build_info(NULL), BLASIUS_STATUS_BAD_VALUE);
    blasius_build_info b;
    memset(&b, 0x5a, sizeof b);
    CHECK_STATUS(blasius_get_build_info(&b), BLASIUS_STATUS_OK);
    printf("build info: lapacke_adapter %d, adapter_pin_slots %d, used {%d, %d}, cap %d\n", b.lapacke_adapter, b.adapter_pin_slots,
           b.adapter_pin_slots_used[BLASIUS_WIDTH_LP64], b.adapter_pin_slots_used[BLASIUS_WIDTH_ILP64], b.adapter_pin_cap);
    CHECK(b.lapacke_adapter == BUILD_INFO_LAPACKE_ADAPTER);
    CHECK(b.adapter_pin_slots == BUILD_INFO_ADAPTER_PIN_SLOTS);
    CHECK(b.adapter_pin_cap == (BUILD_INFO_LAPACKE_ADAPTER ? 64 : 0));
    CHECK(b.adapter_pin_slots_used[BLASIUS_WIDTH_LP64] == 0 && b.adapter_pin_slots_used[BLASIUS_WIDTH_ILP64] == 0);
    CHECK(pin_used(BLASIUS_WIDTH_LP64) == 0 && pin_used(BLASIUS_WIDTH_ILP64) == 0);
    /* Reading it resolved nothing. */
    slot_report r;
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &r), BLASIUS_STATUS_OK);
    CHECK(!r.info.active && r.info.swap_count == 0);
    free(r.buf);
    return 0;
}

#ifdef FORTRAN_PROVIDER_A
/* LAPACKE_dgesv through a looked-up pointer on a 2x2 system: b[0], which is
 * 10 * the tag of the fixture whose Fortran dgesv ran. */
typedef int dgesv_fn(int, int, int, double*, int, int*, double*, int);
static double dgesv_through(void (*fn)(void)) {
    double a[4] = {1.0, 0.0, 0.0, 1.0};
    double b[2] = {1.0, 1.0};
    int ipiv[2] = {0, 0};
    const int info = ((dgesv_fn*)fn)(102 /* LAPACK_COL_MAJOR */, 2, 1, a, 2, ipiv, b, 2);
    return info == 0 ? b[0] : -1.0;
}

/* A LAPACKE routine served through the LAPACKE Adapter: reported as such, and
 * looked up as the provider's pinned Adapter entry, which does not follow a
 * Swap. */
static int case_adapter(void) {
    const blasius_provider_spec f = fixture(FORTRAN_PROVIDER_A, "fxf_", 0);
    const blasius_provider_spec base = fixture(GAP_BASELINE_LIB, "fxb_", 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &f), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_baseline(BLASIUS_DENSE_LP64, &base), BLASIUS_STATUS_OK);
    void (*fn)(void) = NULL;
    CHECK(pin_used(BLASIUS_WIDTH_LP64) == 0);
#if ADAPTER_PIN_SLOTS > 0
    CHECK_STATUS(blasius_lookup("LAPACKE_dgesv", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_OK);
    CHECK(fn != NULL && dgesv_through(fn) == 10.0);
    CHECK(pin_used(BLASIUS_WIDTH_LP64) == 1); /* the provider's identity took a slot */
    void (*named)(void) = NULL;
    CHECK_STATUS(blasius_lookup_named(&f, BLASIUS_WIDTH_LP64, "LAPACKE_dgesv", &named), BLASIUS_STATUS_OK);
    CHECK(named == fn);
    CHECK(pin_used(BLASIUS_WIDTH_LP64) == 1); /* the same identity: no new slot */
#else                                         /* a BLASIUS_ADAPTER_PIN_SLOTS=0 build has no pinned entries */
    CHECK_STATUS(blasius_lookup("LAPACKE_dgesv", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_UNSUPPORTED);
    CHECK(fn == NULL);
    (void)dgesv_through;
    /* Told apart from a full pool by build info: the build has no slots. */
    blasius_build_info b;
    CHECK_STATUS(blasius_get_build_info(&b), BLASIUS_STATUS_OK);
    CHECK(b.adapter_pin_slots == 0 && b.adapter_pin_slots_used[BLASIUS_WIDTH_LP64] == 0);
#endif
    CHECK(pin_used(BLASIUS_WIDTH_ILP64) == 0);
    route_report rr;
    CHECK_STATUS(get_route("LAPACKE_dgesv", BLASIUS_WIDTH_LP64, &rr), BLASIUS_STATUS_OK);
    CHECK(rr.r.route == BLASIUS_ROUTE_ADAPTER && capi_streq(rr.r.provider, FORTRAN_PROVIDER_A));
    coverage_report c;
    CHECK_STATUS(get_coverage(BLASIUS_DENSE_LP64, &c), BLASIUS_STATUS_OK);
    printf("adapter coverage: %zu routines, %zu native, %zu adapter, %zu gaps\n", c.c.routine_count, c.c.native_count, c.c.adapter_count,
           c.c.n_gaps);
    CHECK(c.c.adapter_count > 0 && c.c.native_count + c.c.adapter_count + c.c.n_gaps == c.c.routine_count);
    free(c.buf);
    return 0;
}
#endif

/* ---- eager load --------------------------------------------------------------------------------------- */

static void expect_inactive(blasius_slot slot) {
    slot_report r;
    CHECK_STATUS(get_slot(slot, &r), BLASIUS_STATUS_OK);
    CHECK(r.info.active == 0 && r.info.swap_count == 0);
    free(r.buf);
}

static int case_load_all(void) {
    const blasius_provider_spec a = swap_fixture(1, 0);
    const blasius_provider_spec base = fixture(GAP_BASELINE_LIB, "fxb_", 0);
    const blasius_provider_spec missing = fixture("/nonexistent/libblasius_no_such_provider.so", "fx_", 1);
    blasius_provider_spec unknown_sparse = {0};
    unknown_sparse.name = "no_such_sparse_provider";
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_baseline(BLASIUS_DENSE_LP64, &base), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &missing), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_provider(BLASIUS_SPARSE_ILP64, &unknown_sparse), BLASIUS_STATUS_OK);

    /* Too small: the count, and nothing opened. */
    size_t needed = 0;
    CHECK_STATUS(blasius_load_all(NULL, 0, &needed), BLASIUS_STATUS_BUFFER_TOO_SMALL);
    CHECK(needed == 3);
    blasius_slot_status two[2];
    CHECK_STATUS(blasius_load_all(two, 2, &needed), BLASIUS_STATUS_BUFFER_TOO_SMALL);
    expect_inactive(BLASIUS_DENSE_LP64);
    expect_inactive(BLASIUS_DENSE_ILP64);
    expect_inactive(BLASIUS_SPARSE_ILP64);
    CHECK_STATUS(blasius_load_all(NULL, 4, &needed), BLASIUS_STATUS_BAD_VALUE);

    blasius_slot_status st[4];
    memset(st, 0x5a, sizeof st);
    CHECK_STATUS(blasius_load_all(st, 4, &needed), BLASIUS_STATUS_OK);
    CHECK(needed == 3);
    for (size_t i = 0; i < needed; ++i) {
        printf("load_all: slot %d -> %s\n", (int)st[i].slot, blasius_status_string(st[i].status));
    }
    CHECK(st[0].slot == BLASIUS_DENSE_LP64 && st[0].status == BLASIUS_STATUS_OK);
    CHECK(st[1].slot == BLASIUS_DENSE_ILP64 && st[1].status == BLASIUS_STATUS_LIBRARY_NOT_FOUND);
    CHECK(st[2].slot == BLASIUS_SPARSE_ILP64 && st[2].status == BLASIUS_STATUS_LIBRARY_NOT_FOUND);

    /* Configured Slots are open; the rest are not. */
    slot_report r;
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &r), BLASIUS_STATUS_OK);
    CHECK(r.info.active == 1 && capi_streq(r.info.library_path, SWAP_PROVIDER_A));
    free(r.buf);
    CHECK_STATUS(get_slot(BLASIUS_DENSE_ILP64, &r), BLASIUS_STATUS_OK);
    CHECK(r.info.last_failure_status == BLASIUS_STATUS_LIBRARY_NOT_FOUND); /* fell back, as a first call would */
    free(r.buf);
    CHECK_STATUS(get_slot(BLASIUS_SPARSE_ILP64, &r), BLASIUS_STATUS_OK);
    CHECK(r.info.active == 1 && capi_streq(r.info.provider_name, "reference"));
    free(r.buf);
    expect_inactive(BLASIUS_SPARSE_LP64);

    /* Its Baseline provider is open: coverage needs no other open for a Gap. */
    coverage_report c;
    CHECK_STATUS(get_coverage(BLASIUS_DENSE_LP64, &c), BLASIUS_STATUS_OK);
    CHECK(capi_streq(c.c.baseline_provider, GAP_BASELINE_LIB));
    free(c.buf);

    /* Again: every Slot has resolved, so each is reported as its first use
     * left it (open, the fallbacks included), and A still serves. Dense ILP64
     * fell back to the Shipped baseline; a build without one has nothing there. */
    CHECK_STATUS(blasius_load_all(st, 4, &needed), BLASIUS_STATUS_OK);
    CHECK(needed == 3);
    for (size_t i = 0; i < needed; ++i) {
        printf("load_all again: slot %d -> %s\n", (int)st[i].slot, blasius_status_string(st[i].status));
        const int open = TEST_SHIPPED_BASELINE || st[i].slot != BLASIUS_DENSE_ILP64;
        CHECK(st[i].status == (open ? BLASIUS_STATUS_OK : BLASIUS_STATUS_LIBRARY_NOT_FOUND));
    }
    CHECK(lp64_tag() == 1);
    return 0;
}

/* Nothing configured: nothing to open. */
static int case_load_none(void) {
    size_t needed = 7;
    CHECK_STATUS(blasius_load_all(NULL, 0, &needed), BLASIUS_STATUS_OK);
    CHECK(needed == 0);
    expect_inactive(BLASIUS_DENSE_LP64);
    expect_inactive(BLASIUS_DENSE_ILP64);
    expect_inactive(BLASIUS_SPARSE_LP64);
    expect_inactive(BLASIUS_SPARSE_ILP64);
    return 0;
}

/* ---- thread endpoint ----------------------------------------------------------------------------------- */

static int case_threads(void) {
    CHECK_STATUS(blasius_set_num_threads(-1), BLASIUS_STATUS_BAD_VALUE);
    capi_explained e;
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(capi_streq(e.p.value, "(unset)"));
    capi_release(&e);

    /* Before any provider: recorded, and applied at the Swap's prepare. */
    CHECK_STATUS(blasius_set_num_threads(3), BLASIUS_STATUS_OK);
    const blasius_provider_spec a = swap_fixture(1, 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &a), BLASIUS_STATUS_OK);
    CHECK(lp64_tag() == 1);
    CHECK(blasius_get_num_threads() == 3);

    /* After: applied now. Still the Application override of `threads`. */
    CHECK_STATUS(blasius_set_num_threads(5), BLASIUS_STATUS_OK);
    CHECK(blasius_get_num_threads() == 5);
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(capi_streq(e.p.value, "5") && e.p.source == BLASIUS_SOURCE_APPLICATION);
    capi_release(&e);

    /* The per-width thread-control kind is in introspection. */
    slot_report r;
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &r), BLASIUS_STATUS_OK);
    CHECK(r.info.thread_control == BLASIUS_THREAD_CONTROL_OPENBLAS && r.info.control_kind == BLASIUS_THREAD_CONTROL_KIND_COUNT &&
          r.info.serving_runtime == NULL);
    free(r.buf);

    CHECK(blasius_version() != NULL && strchr(blasius_version(), '.') != NULL);
    return 0;
}

/* Every Active provider lacks a control API: recorded, but unsupported. */
static int case_threads_unsupported(void) {
    const blasius_provider_spec cov = fixture(COVERAGE_PROVIDER, "fxc_", 0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &cov), BLASIUS_STATUS_OK);
    void (*fn)(void) = NULL;
    CHECK_STATUS(blasius_lookup("cblas_dgemm", BLASIUS_WIDTH_LP64, &fn), BLASIUS_STATUS_OK);
    slot_report r;
    CHECK_STATUS(get_slot(BLASIUS_DENSE_LP64, &r), BLASIUS_STATUS_OK);
    CHECK(r.info.thread_control == BLASIUS_THREAD_CONTROL_NONE && r.info.control_kind == BLASIUS_THREAD_CONTROL_KIND_NONE &&
          r.info.serving_runtime == NULL);
    free(r.buf);
    CHECK_STATUS(blasius_set_num_threads(2), BLASIUS_STATUS_UNSUPPORTED);
    capi_explained e;
    CHECK_STATUS(capi_explain(BLASIUS_FIELD_THREADS, BLASIUS_DENSE_LP64, &e), BLASIUS_STATUS_OK);
    CHECK(capi_streq(e.p.value, "2") && e.p.source == BLASIUS_SOURCE_APPLICATION);
    capi_release(&e);
    CHECK(blasius_get_num_threads() == 2);
    return 0;
}

int main(int argc, char** argv) {
    capi_clean_environment();
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc != 2) {
        fprintf(stderr, "usage: %s <case>\n", argv[0]);
        return 2;
    }
    const char* c = argv[1];
    if (strcmp(c, "introspect") == 0) { return case_introspect(); }
    if (strcmp(c, "lookup") == 0) { return case_lookup(); }
    if (strcmp(c, "lapack_info") == 0) { return case_lapack_info(); }
    if (strcmp(c, "lapack_info_classify") == 0) { return case_lapack_info_classify(); }
    if (strcmp(c, "named") == 0) { return case_named(); }
    if (strcmp(c, "raw") == 0) { return case_raw(); }
    if (strcmp(c, "coverage") == 0) { return case_coverage(); }
    if (strcmp(c, "build_info") == 0) { return case_build_info(); }
#ifdef FORTRAN_PROVIDER_A
    if (strcmp(c, "adapter") == 0) { return case_adapter(); }
#endif
    if (strcmp(c, "load_all") == 0) { return case_load_all(); }
    if (strcmp(c, "load_none") == 0) { return case_load_none(); }
    if (strcmp(c, "threads") == 0) { return case_threads(); }
    if (strcmp(c, "threads_unsupported") == 0) { return case_threads_unsupported(); }
    fprintf(stderr, "unknown case '%s'\n", c);
    return 2;
}
