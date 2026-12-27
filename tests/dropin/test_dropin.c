/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_dropin.c
 * @brief The drop-in libraries in front of the real libblasius, called through the global scope as
 *        the extension modules of the NumPy and SciPy wheels are:
 *
 *   test_dropin [bypassed]
 *
 * The names reach the Active provider of their own width, and follow a Swap. The libraries are not
 * a Bypass, and a provider that names one of them is refused, because BLASius would call itself.
 *
 * With `bypassed` an LD_PRELOADed provider takes the cblas_ddot of a Consumer. That is a Bypass, and
 * must still be reported, alone, while the drop-in libraries are loaded.
 *
 * Provider fixture: src/mgr/test_fortran_names_provider.c, whose ddot returns its tag times the
 * product.
 */
#define _DEFAULT_SOURCE /* RTLD_DEFAULT */

#include <dlfcn.h>
#include <stdint.h>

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

/** @brief Every spelling reaches the provider with this tag at 32-bit (@p lp64) and 64-bit integers. */
static void check_calls(double lp64, double ilp64) {
    /* Not const: Fortran's declaration doesn't say so, and a call has to use the function's own type. */
    double x[3] = {1.0, 2.0, 3.0};
    double y[3] = {4.0, 5.0, 6.0};
    int32_t n = 3;
    int32_t one = 1;
    int64_t n64 = 3;
    int64_t one64 = 1;
    CHECK(((double (*)(int32_t, const double*, int32_t, const double*, int32_t))global("scipy_cblas_ddot"))(3, kX, 1, kY, 1) ==
          32.0 * lp64);
    CHECK(((double (*)(int64_t, const double*, int64_t, const double*, int64_t))global("scipy_cblas_ddot64_"))(3, kX, 1, kY, 1) ==
          32.0 * ilp64);
    CHECK(((double (*)(int32_t*, double*, int32_t*, double*, int32_t*))global("scipy_ddot_"))(&n, x, &one, y, &one) == 32.0 * lp64);
    CHECK(((double (*)(int64_t*, double*, int64_t*, double*, int64_t*))global("scipy_ddot_64_"))(&n64, x, &one64, y, &one64) ==
          32.0 * ilp64);
}

static blasius_provider_spec spec(const char* path, const char* prefix, int ilp64) {
    blasius_provider_spec s = {0};
    s.path = path;
    s.prefix = prefix;
    s.suffix = ilp64 ? "64_" : "";
    return s;
}

/** @brief The number of Bypasses the last publish at @p slot found. */
static size_t bypasses(blasius_slot slot) {
    char buf[8192];
    blasius_bypass_report r;
    CHECK_STATUS(blasius_get_bypasses(slot, &r, buf, sizeof buf, NULL), BLASIUS_STATUS_OK);
    for (size_t i = 0; i < r.n_bypasses; ++i) {
        printf("bypass: %s -> %s\n", r.bypasses[i].consumer, r.bypasses[i].object);
        CHECK(strcmp(r.bypasses[i].consumer, CONSUMER) == 0);
    }
    return r.n_bypasses;
}

int main(int argc, char** argv) {
    capi_clean_environment();
    const int bypassed = argc == 2 && strcmp(argv[1], "bypassed") == 0;

    CHECK(dlopen(DROPIN_ILP64, RTLD_NOW | RTLD_GLOBAL) != NULL);
    CHECK(dlopen(DROPIN_LP64, RTLD_NOW | RTLD_GLOBAL) != NULL);
    if (bypassed) { CHECK(dlopen(CONSUMER, RTLD_NOW | RTLD_LOCAL) != NULL); }

    const blasius_provider_spec first = spec(PROVIDER_1, "fxn_", 0);
    const blasius_provider_spec first64 = spec(PROVIDER_1, "fxn_", 1);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &first), BLASIUS_STATUS_OK);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &first64), BLASIUS_STATUS_OK);
    check_calls(1.0, 1.0);

    /* One width at a time: the other keeps its provider. */
    const blasius_provider_spec second = spec(PROVIDER_2, "fxn_", 0);
    const blasius_provider_spec second64 = spec(PROVIDER_2, "fxn_", 1);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &second), bypassed ? BLASIUS_STATUS_SWAPPED_WITH_BYPASS : BLASIUS_STATUS_OK);
    CHECK(bypasses(BLASIUS_DENSE_LP64) == (bypassed ? 1 : 0));
    check_calls(2.0, 1.0);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &second64), BLASIUS_STATUS_OK);
    CHECK(bypasses(BLASIUS_DENSE_ILP64) == 0);
    check_calls(2.0, 2.0);

    /* Named as a provider, a drop-in library leads back here: refused, and nothing changes. */
    const blasius_provider_spec self = spec(DROPIN_LP64, "scipy_", 0);
    const blasius_provider_spec self64 = spec(DROPIN_ILP64, "scipy_", 1);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_LP64, &self), BLASIUS_STATUS_UNSUPPORTED);
    CHECK_STATUS(blasius_set_provider(BLASIUS_DENSE_ILP64, &self64), BLASIUS_STATUS_UNSUPPORTED);
    check_calls(2.0, 2.0);
    printf("ok\n");
    return 0;
}
