// SPDX-License-Identifier: Apache-2.0
/**
 * @file fake_stubs.c
 * @brief Every CBLAS and LAPACKE name BLASius knows (plain and _64), as a function that reports
 *        "INTRUDED <name>" and exits 42: loaded RTLD_GLOBAL, it shows any provider-internal call
 *        that lands on a global stub instead of the provider's own definition.
 *
 * Generated from the .inc tables by the preprocessor.
 */

#include <string.h>
#include <unistd.h>

/** @brief Report that stub @p name was called, then exit 42 (no stdio, no atexit handlers). */
static void hit(const char* name) {
    ssize_t r = write(2, "INTRUDED ", 9);
    r += write(2, name, strlen(name));
    r += write(2, "\n", 1);
    (void)r;
    _exit(42);
}

/** @brief One table entry: a stub for the plain name and one for its `_64` name. */
#define BL_FN(ret, name, params, args) \
    void name(void) { hit(#name); }    \
    void name##_64(void) { hit(#name "_64"); }
#include "cblas_functions.inc"
#include "lapacke_functions.inc"
#undef BL_FN
