/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file static_main.c
 * @brief Registration with a static libblasius: early_reg.c registers "early"
 *        before libblasius's initialisers have run, and mangled_reg.c registers the preset-less
 *        "fakeblas" through blasius/register_provider.h.
 *
 * The environment selects both: BLASIUS_DENSE_LP64_PROVIDER=early,
 * BLASIUS_DENSE_ILP64_PROVIDER=fakeblas.
 */
#define _GNU_SOURCE

#define BLASIUS_PREFIXED
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "blasius/blasius.h"
#include "blasius/blasius_runtime.h"

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                                 \
        }                                                                            \
    } while (0)

extern int g_early_guard_was_set;
extern int g_early_status;
#ifdef STATIC_REG_FORTRAN
double blasius_ddot_64_(const long long* n, const double* x, const long long* incx, const double* y, const long long* incy);
#endif

int main(void) {
    static const double ones[3] = {1.0, 1.0, 1.0};
    char name[64];
    snprintf(name, sizeof name, "__BLASIUS_INSTANCE_%ld", (long)getpid());
    printf("at registration the instance guard had%s run; it has%s run by main\n", g_early_guard_was_set ? "" : " not",
           getenv(name) != NULL ? "" : " not");
    /* The registering constructor ran first, and libblasius's initialiser after it. */
    CHECK(g_early_guard_was_set == 0);
    CHECK(getenv(name) != NULL);
    CHECK(g_early_status == BLASIUS_STATUS_OK);

    CHECK(blasius_cblas_ddot(3, ones, 1, ones, 1) == 7003.0);
    CHECK(blasius_cblas_ddot_64(3, ones, 1, ones, 1) == 5003.0);

#ifdef STATIC_REG_FORTRAN
    /* The registered table carries the provider's Fortran names too. */
    const long long n = 3;
    const long long one = 1;
    CHECK(blasius_ddot_64_(&n, ones, &one, ones, &one) == 6003.0);
#endif

    static char buf[4096];
    blasius_slot_info info;
    CHECK(blasius_get_slot_info(BLASIUS_DENSE_ILP64, &info, buf, sizeof buf, NULL) == BLASIUS_STATUS_OK);
    CHECK(info.binding == BLASIUS_BINDING_STATIC_LINK);
    CHECK(strcmp(info.provider_name, "fakeblas") == 0);
    CHECK(strcmp(info.prefix, "fk_") == 0 && strcmp(info.suffix, "64_") == 0);
    printf("static libblasius: ok\n");
    return 0;
}
