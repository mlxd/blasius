/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_system_names.c
 * @brief The drop-in libraries that carry the names of a distribution's own (libblas.so.3 and the
 *        others), in front of the real libblasius:
 *
 *   test_system_names calls <family>     loaded as a Python extension module loads its BLAS, with
 *                                        RTLD_LOCAL: every spelling reaches the Active provider of
 *                                        its width from the global scope, and follows a Swap; each
 *                                        file is refused as a provider
 *   test_system_names search             LD_LIBRARY_PATH names the drop-in directory: no provider
 *                                        found by name is one of its files
 *   test_system_names needs_dropin       the same, for a provider that needs a libblas.so.3 and is
 *                                        given the drop-in one: refused, where it would call itself
 *   test_system_names needs_real         without LD_LIBRARY_PATH the same provider serves
 *   test_system_names real_beside        a real libblas.so.3 is a provider, whatever its name, with
 *                                        the drop-in one loaded
 *   test_system_names bypass <0|1>       LD_PRELOAD names the drop-in libblas.so.3 (0) or the real
 *                                        one (1), which takes a Consumer's call: only the second is
 *                                        a Bypass
 *   test_system_names preload            LD_PRELOAD names both: the `preload` source takes the real one
 *   test_system_names preload_none       LD_PRELOAD names the drop-in one: `preload` finds nothing
 *
 * <family> is lp64 (libblas.so.3), plain64 (libblas64.so.3) or suffix64 (libblas64_.so.3).
 * Provider fixture: src/mgr/test_fortran_names_provider.c, whose ddot is its tag times the product.
 */
#define _DEFAULT_SOURCE /* RTLD_DEFAULT */

#include <dlfcn.h>
#include <stdint.h>

#define BLASIUS_PREFIXED
#include "blasius/blasius.h"
#include "blasius/blasius_runtime.h"
#include "capi_test.h"

static const double kX[3] = {1.0, 2.0, 3.0};
static const double kY[3] = {4.0, 5.0, 6.0};

/** @brief The function the loader would bind @p name to; its type is the caller's business. */
static void* global(const char* name) {
    void* fn = dlsym(RTLD_DEFAULT, name);
    if (fn == NULL) { fprintf(stderr, "%s is not in the global scope\n", name); }
    CHECK(fn != NULL);
    return fn;
}

static void check_fortran(const char* name, int ilp64, double want) {
    /* Not const: Fortran's declaration doesn't say so, and a call has to use the function's own type. */
    double x[3] = {1.0, 2.0, 3.0};
    double y[3] = {4.0, 5.0, 6.0};
    int32_t n = 3;
    int32_t one = 1;
    int64_t n64 = 3;
    int64_t one64 = 1;
    void* fn = global(name);
    const double got = ilp64 ? ((double (*)(int64_t*, double*, int64_t*, double*, int64_t*))fn)(&n64, x, &one64, y, &one64)
                             : ((double (*)(int32_t*, double*, int32_t*, double*, int32_t*))fn)(&n, x, &one, y, &one);
    CHECK(got == want);
}

static void check_c(const char* name, int ilp64, double want) {
    void* fn = global(name);
    const double got = ilp64 ? ((double (*)(int64_t, const double*, int64_t, const double*, int64_t))fn)(3, kX, 1, kY, 1)
                             : ((double (*)(int32_t, const double*, int32_t, const double*, int32_t))fn)(3, kX, 1, kY, 1);
    CHECK(got == want);
}

static blasius_status choose(blasius_slot slot, const char* path, const char* prefix, const char* suffix) {
    blasius_provider_spec s = {0};
    s.path = path;
    s.prefix = prefix;
    s.suffix = suffix;
    return blasius_set_provider(slot, &s);
}

/** @brief As choose(), for a name the loader searches for, or a provider word. */
static blasius_status choose_name(blasius_slot slot, const char* lib, const char* word) {
    blasius_provider_spec s = {0};
    s.lib = lib;
    s.name = word;
    return blasius_set_provider(slot, &s);
}

/** @brief Whether the last failed Swap of @p slot says that it met a drop-in library. */
static int refused_as_dropin(blasius_slot slot) {
    char buf[8192];
    blasius_slot_info info;
    CHECK_STATUS(blasius_get_slot_info(slot, &info, buf, sizeof buf, NULL), BLASIUS_STATUS_OK);
    if (info.last_failure != NULL) { printf("%s\n", info.last_failure); }
    return info.last_failure != NULL && strstr(info.last_failure, "a drop-in library") != NULL;
}

/** @brief Give @p slot PROVIDER_1 and use it: from here on a choice is a Swap, whose status says how it went. */
static void settle(blasius_slot slot) {
    const int ilp64 = slot == BLASIUS_DENSE_ILP64;
    CHECK_STATUS(choose(slot, PROVIDER_1, "fxn_", ilp64 ? "64_" : ""), BLASIUS_STATUS_OK);
    CHECK((ilp64 ? blasius_cblas_ddot_64(3, kX, 1, kY, 1) : blasius_cblas_ddot(3, kX, 1, kY, 1)) == 32.0);
}

/** @brief The path of the Active provider of @p slot, in a buffer that the next call overwrites. */
static const char* active(blasius_slot slot) {
    static char buf[8192];
    blasius_slot_info info;
    CHECK_STATUS(blasius_get_slot_info(slot, &info, buf, sizeof buf, NULL), BLASIUS_STATUS_OK);
    CHECK(info.active);
    return info.library_path;
}

static void calls(const char* family) {
    const int ilp64 = strcmp(family, "lp64") != 0;
    const int suffixed = strcmp(family, "suffix64") == 0;
    const char* tail = suffixed ? "64_" : ilp64 ? "64" : "";
    const char* fortran = suffixed ? "ddot_64_" : "ddot_";
    const char* c = suffixed ? "cblas_ddot64_" : "cblas_ddot";
    const char* lapacke = suffixed ? "LAPACKE_dgesv64_" : "LAPACKE_dgesv";
    const char* lapack = suffixed ? "dgesv_64_" : "dgesv_";
    const blasius_slot slot = ilp64 ? BLASIUS_DENSE_ILP64 : BLASIUS_DENSE_LP64;

    CHECK(dlsym(RTLD_DEFAULT, fortran) == NULL);
    /* liblapacke needs the other three. */
    char path[4096];
    (void)snprintf(path, sizeof path, "%s/liblapacke%s.so.3", DROPIN_DIR, tail);
    void* handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) { fprintf(stderr, "%s\n", dlerror()); }
    CHECK(handle != NULL);
    (void)global(lapack);
    (void)global(lapacke);

    CHECK_STATUS(choose(slot, PROVIDER_1, "fxn_", ilp64 ? "64_" : ""), BLASIUS_STATUS_OK);
    check_fortran(fortran, ilp64, 32.0);
    check_c(c, ilp64, 32.0);
    CHECK_STATUS(choose(slot, PROVIDER_2, "fxn_", ilp64 ? "64_" : ""), BLASIUS_STATUS_OK);
    check_fortran(fortran, ilp64, 64.0);
    check_c(c, ilp64, 64.0);

    static const char* const kParts[] = {"blas", "cblas", "lapack", "lapacke"};
    for (size_t i = 0; i < sizeof kParts / sizeof *kParts; ++i) {
        (void)snprintf(path, sizeof path, "%s/lib%s%s.so.3", DROPIN_DIR, kParts[i], tail);
        CHECK_STATUS(choose(slot, path, "", suffixed ? "64_" : ""), BLASIUS_STATUS_UNSUPPORTED);
        CHECK(refused_as_dropin(slot));
    }
    check_fortran(fortran, ilp64, 64.0);
}

static void search(void) {
    /* Chosen before the first call, a drop-in library is refused at it, and the Baseline provider serves. */
    blasius_provider_spec baseline = {0};
    baseline.path = PROVIDER_1;
    baseline.prefix = "fxn_";
    CHECK_STATUS(blasius_set_baseline(BLASIUS_DENSE_LP64, &baseline), BLASIUS_STATUS_OK);
    CHECK_STATUS(choose_name(BLASIUS_DENSE_LP64, "libblas.so.3", NULL), BLASIUS_STATUS_OK);
    CHECK(blasius_cblas_ddot(3, kX, 1, kY, 1) == 32.0);
    CHECK(strcmp(active(BLASIUS_DENSE_LP64), PROVIDER_1) == 0);
    settle(BLASIUS_DENSE_ILP64);

    static const char* const kLp64[] = {"libblas.so.3", "libcblas.so.3", "liblapack.so.3", "liblapacke.so.3"};
    static const char* const kIlp64[] = {"libblas64.so.3", "libcblas64.so.3", "liblapack64.so.3", "liblapacke64.so.3"};
    for (size_t i = 0; i < 4; ++i) {
        CHECK_STATUS(choose_name(BLASIUS_DENSE_LP64, kLp64[i], NULL), BLASIUS_STATUS_UNSUPPORTED);
        CHECK(refused_as_dropin(BLASIUS_DENSE_LP64));
        CHECK_STATUS(choose_name(BLASIUS_DENSE_ILP64, kIlp64[i], NULL), BLASIUS_STATUS_UNSUPPORTED);
        CHECK(refused_as_dropin(BLASIUS_DENSE_ILP64));
    }
    /* The words that ask the loader. What they find depends on the machine: a library that is not
       ours, or nothing. A call then ends, whoever serves it. */
    static const char* const kWords[] = {"netlib", "openblas", "auto"};
    for (size_t i = 0; i < sizeof kWords / sizeof *kWords; ++i) {
        const blasius_status st = choose_name(BLASIUS_DENSE_LP64, NULL, kWords[i]);
        printf("%s: %s\n", kWords[i], blasius_status_string(st));
        if (st != BLASIUS_STATUS_OK) { continue; }
        printf("  %s\n", active(BLASIUS_DENSE_LP64));
        CHECK(strstr(active(BLASIUS_DENSE_LP64), DROPIN_DIR) == NULL);
        check_fortran("ddot_", 0, 32.0);
        check_c("cblas_ddot", 0, 32.0);
    }
}

/** @brief The Consumer's cblas_ddot is bound to a preloaded libblas.so.3: @p real, or the drop-in one. */
static void bypass(int real) {
    settle(BLASIUS_DENSE_LP64);
    void* handle = dlopen(CONSUMER, RTLD_NOW | RTLD_LOCAL);
    CHECK(handle != NULL);
    CHECK_STATUS(choose(BLASIUS_DENSE_LP64, PROVIDER_2, "fxn_", ""), real ? BLASIUS_STATUS_SWAPPED_WITH_BYPASS : BLASIUS_STATUS_OK);
    char buf[8192];
    blasius_bypass_report r;
    CHECK_STATUS(blasius_get_bypasses(BLASIUS_DENSE_LP64, &r, buf, sizeof buf, NULL), BLASIUS_STATUS_OK);
    CHECK(r.n_bypasses == (size_t)real);
    if (real) { CHECK(strcmp(r.bypasses[0].consumer, CONSUMER) == 0 && strcmp(capi_base(r.bypasses[0].object), "libblas.so.3") == 0); }
    /* The scan of every module tells the two apart as well. */
    CHECK_STATUS(blasius_scan_bypasses(BLASIUS_DENSE_LP64, &r, buf, sizeof buf, NULL), BLASIUS_STATUS_OK);
    CHECK((r.n_bypasses > 0) == (real != 0));
    CHECK(((double (*)(void))dlsym(handle, "consumer_ddot"))() == (real ? 300.0 : 6.0));
}

int main(int argc, char** argv) {
    capi_clean_environment();
    CHECK(argc >= 2);
    const char* const mode = argv[1];
    if (strcmp(mode, "calls") == 0) {
        CHECK(argc == 3);
        calls(argv[2]);
    } else if (strcmp(mode, "search") == 0) {
        search();
    } else if (strcmp(mode, "needs_dropin") == 0) {
        settle(BLASIUS_DENSE_LP64);
        CHECK_STATUS(choose(BLASIUS_DENSE_LP64, TOY_CBLAS, "", ""), BLASIUS_STATUS_UNSUPPORTED);
        CHECK(refused_as_dropin(BLASIUS_DENSE_LP64));
    } else if (strcmp(mode, "needs_real") == 0) {
        CHECK_STATUS(choose(BLASIUS_DENSE_LP64, TOY_CBLAS, "", ""), BLASIUS_STATUS_OK);
        CHECK(blasius_cblas_ddot(3, kX, 1, kY, 1) == 3200.0);
    } else if (strcmp(mode, "real_beside") == 0) {
        CHECK(dlopen(DROPIN_DIR "/libblas.so.3", RTLD_NOW | RTLD_LOCAL) != NULL);
        CHECK_STATUS(choose(BLASIUS_DENSE_LP64, TOY_BLAS, "", ""), BLASIUS_STATUS_OK);
        /* Through the drop-in library's ddot_, which is ahead of the toy's in the global scope. */
        check_fortran("ddot_", 0, 3200.0);
    } else if (strcmp(mode, "bypass") == 0) {
        CHECK(argc == 3);
        bypass(strcmp(argv[2], "1") == 0);
    } else if (strcmp(mode, "preload") == 0) {
        CHECK_STATUS(choose_name(BLASIUS_DENSE_LP64, NULL, "preload"), BLASIUS_STATUS_OK);
        check_fortran("ddot_", 0, 3200.0);
    } else {
        CHECK(strcmp(mode, "preload_none") == 0);
        settle(BLASIUS_DENSE_LP64);
        CHECK_STATUS(choose_name(BLASIUS_DENSE_LP64, NULL, "preload"), BLASIUS_STATUS_LIBRARY_NOT_FOUND);
    }
    printf("ok\n");
    return 0;
}
