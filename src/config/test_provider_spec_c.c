/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_provider_spec_c.c
 * @brief Compiled as C: proves blasius_provider_spec.h is a C header and the C layer works from C.
 */
/* NOLINTBEGIN(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling): CHECK reports with fprintf; the Annex K _s functions are absent from glibc */
#include <stdio.h>
#include <string.h>

#include "blasius/blasius_provider_spec.h"

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                                \
        }                                                                            \
    } while (0)

int main(void) {
    const char* text = "mkl,threading=serial,prefix=a\\,b";
    char storage[64];
    char out[64];
    size_t needed = 0;
    blasius_provider_spec spec = {0};

    CHECK(blasius_provider_spec_parse(text, &spec, storage, sizeof storage, &needed) == BLASIUS_STATUS_OK);
    CHECK(strcmp(spec.name, "mkl") == 0);
    CHECK(spec.path == NULL && spec.lib == NULL);
    CHECK(strcmp(spec.prefix, "a,b") == 0);
    CHECK(spec.threading == BLASIUS_THREADING_SERIAL);
    CHECK(spec.binding == BLASIUS_BINDING_UNSET);

    CHECK(blasius_provider_spec_format(&spec, out, sizeof out, &needed) == BLASIUS_STATUS_OK);
    CHECK(strcmp(out, "mkl,prefix=a\\,b,threading=serial") == 0);
    CHECK(needed == strlen(out) + 1);

    CHECK(blasius_provider_spec_parse("mkl,nope=1", &spec, storage, sizeof storage, NULL) == BLASIUS_STATUS_UNKNOWN_KEY);
    CHECK(blasius_provider_spec_parse("", &spec, storage, sizeof storage, NULL) == BLASIUS_STATUS_INCOMPLETE_IDENTITY);
    CHECK(blasius_provider_spec_parse("mkl,omp=cuda", &spec, storage, sizeof storage, NULL) == BLASIUS_STATUS_BAD_VALUE);

    /* The Fortran return convention: parsed, formatted, and checked as other enum fields are. */
    CHECK(blasius_provider_spec_parse("mkl,fortran_returns=f2c", &spec, storage, sizeof storage, NULL) == BLASIUS_STATUS_OK);
    CHECK(spec.fortran_returns == BLASIUS_FORTRAN_RETURNS_F2C);
    spec.fortran_returns = BLASIUS_FORTRAN_RETURNS_INTEL;
    CHECK(blasius_provider_spec_format(&spec, out, sizeof out, NULL) == BLASIUS_STATUS_OK);
    CHECK(strcmp(out, "mkl,fortran_returns=intel") == 0);
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): an out-of-range value is the case under test */
    spec.fortran_returns = (blasius_fortran_returns)42;
    CHECK(blasius_provider_spec_format(&spec, out, sizeof out, NULL) == BLASIUS_STATUS_BAD_VALUE);
    CHECK(blasius_provider_spec_parse("mkl,fortran_returns=g77", &spec, storage, sizeof storage, NULL) == BLASIUS_STATUS_BAD_VALUE);

    /* The CBLAS source: the same three words as lapacke, and an unset one is not written. */
    CHECK(blasius_provider_spec_parse("mkl,cblas=adapter", &spec, storage, sizeof storage, NULL) == BLASIUS_STATUS_OK);
    CHECK(spec.cblas == BLASIUS_CBLAS_ADAPTER && spec.lapacke == BLASIUS_LAPACKE_UNSET);
    spec.cblas = BLASIUS_CBLAS_NATIVE;
    CHECK(blasius_provider_spec_format(&spec, out, sizeof out, NULL) == BLASIUS_STATUS_OK);
    CHECK(strcmp(out, "mkl,cblas=native") == 0);
    spec.cblas = BLASIUS_CBLAS_UNSET;
    CHECK(blasius_provider_spec_format(&spec, out, sizeof out, NULL) == BLASIUS_STATUS_OK);
    CHECK(strcmp(out, "mkl") == 0);
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): an out-of-range value is the case under test */
    spec.cblas = (blasius_cblas)42;
    CHECK(blasius_provider_spec_format(&spec, out, sizeof out, NULL) == BLASIUS_STATUS_BAD_VALUE);
    CHECK(blasius_provider_spec_parse("mkl,cblas=auto_", &spec, storage, sizeof storage, NULL) == BLASIUS_STATUS_BAD_VALUE);
    return 0;
}
/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling) */
