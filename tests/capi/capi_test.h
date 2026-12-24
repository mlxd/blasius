/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file capi_test.h
 * @brief Shared by the C-ABI tests (C11, no C++ in the translation unit): checks, a clean
 *        environment, and an explain helper that owns its buffer.
 */
#ifndef BLASIUS_CAPI_TEST_H
#define BLASIUS_CAPI_TEST_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blasius/blasius_config.h"

extern char** environ;

/** @brief Fail the test (print the location and exit 1) unless @p cond holds. */
#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                                 \
        }                                                                            \
    } while (0)

/** @brief Fail the test unless @p call returns status @p want; prints both statuses by name. */
#define CHECK_STATUS(call, want)                                                                                            \
    do {                                                                                                                    \
        const blasius_status got_ = (call);                                                                                 \
        if (got_ != (want)) {                                                                                               \
            fprintf(stderr, "%s:%d: %s returned %s, expected %s\n", __FILE__, __LINE__, #call, blasius_status_string(got_), \
                    blasius_status_string(want));                                                                           \
            exit(1);                                                                                                        \
        }                                                                                                                   \
    } while (0)

/**
 * @brief Unset every BLASIUS_* variable and point BLASIUS_CONFIG at no file, so nothing outside the
 *        test configures BLASius.
 *
 * Call before any BLASius call.
 */
static inline void capi_clean_environment(void) {
    for (;;) {
        char name[256];
        int found = 0;
        for (char** e = environ; *e != NULL; ++e) {
            if (strncmp(*e, "BLASIUS_", 8) != 0) { continue; }
            const char* eq = strchr(*e, '=');
            const size_t n = eq != NULL ? (size_t)(eq - *e) : strlen(*e);
            if (n >= sizeof name) { continue; }
            memcpy(name, *e, n);
            name[n] = '\0';
            found = 1;
            break;
        }
        if (!found) { break; }
        unsetenv(name);
    }
    setenv("BLASIUS_CONFIG", "", 1); /* empty: no config file */
}

/** @brief blasius_explain into a buffer this owns, grown as needed. */
typedef struct capi_explained {
    blasius_provenance p;
    void* buf;
} capi_explained;

/**
 * @brief blasius_explain() for field @p f of Slot @p s, retrying with a larger buffer until it fits.
 * @param[out] out Receives the provenance and the buffer its strings point into; release it with capi_release().
 * @return The status of the last blasius_explain() call.
 */
static inline blasius_status capi_explain(blasius_field f, blasius_slot s, capi_explained* out) {
    size_t cap = 0;
    out->buf = NULL;
    for (int attempt = 0; attempt < 16; ++attempt) {
        size_t needed = 0;
        const blasius_status st = blasius_explain(f, s, &out->p, out->buf, cap, &needed);
        if (st != BLASIUS_STATUS_BUFFER_TOO_SMALL) { return st; }
        free(out->buf);
        cap = needed;
        out->buf = malloc(cap);
        if (out->buf == NULL) { return BLASIUS_STATUS_INTERNAL_ERROR; }
    }
    return BLASIUS_STATUS_BUFFER_TOO_SMALL;
}

/** @brief Free the buffer capi_explain() allocated. */
static inline void capi_release(capi_explained* e) {
    free(e->buf);
    e->buf = NULL;
}

/** @brief Whether two C strings are equal; two nulls are equal, a null and a string are not. */
static inline int capi_streq(const char* a, const char* b) {
    if (a == NULL || b == NULL) { return a == b; }
    return strcmp(a, b) == 0;
}

/** @brief The last path component. */
static inline const char* capi_base(const char* path) {
    if (path == NULL) { return NULL; }
    const char* slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

#endif /* BLASIUS_CAPI_TEST_H */
