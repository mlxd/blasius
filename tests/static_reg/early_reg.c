/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file early_reg.c
 * @brief Registration before libblasius's own initialisers.
 *
 * This program links a static libblasius; the constructor below has priority
 * 101, so it runs before every default-priority constructor of the program,
 * libblasius's included (its instance guard, which sets
 * __BLASIUS_INSTANCE_<pid>). It records that the guard had not run yet, and
 * registers a preset-less provider "early" (LP64, plain names) by calling
 * blasius_register_provider directly.
 */
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "blasius/blasius_runtime.h"

int g_early_guard_was_set = -1;
int g_early_status = -1;

static double early_ddot(int n, const double* x, int incx, const double* y, int incy) {
    double s = 0.0;
    for (int i = 0; i < n; ++i) {
        s += x[i * incx] * y[i * incy];
    }
    return 7000.0 + s;
}

__attribute__((constructor(101))) static void early_register(void) {
    char name[64];
    snprintf(name, sizeof name, "__BLASIUS_INSTANCE_%ld", (long)getpid());
    g_early_guard_was_set = getenv(name) != NULL;
    static const blasius_symbol table[] = {
        {"cblas_ddot",  (void (*)(void))&early_ddot},
        {"cblas_dasum", NULL                       },
    };
    g_early_status = (int)blasius_register_provider("early", BLASIUS_WIDTH_LP64, NULL, NULL, table, 2, (const void*)table);
}
