/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file probe_helper.c
 * @brief Helper library for the allocator unit tests.
 *
 * Its only job is to make allocator calls whose return address lies in this
 * library, so the test allocator attributes them to it. A tail call would hand
 * the caller's address to the allocator instead. So it is built with
 * sibling-call optimisation off, and each function has a volatile access left to
 * make after its call.
 */
#define _GNU_SOURCE
#include <malloc.h>
#include <stdlib.h>

void* ta_helper_malloc(size_t n) {
    void* volatile p = malloc(n);
    return p;
}

void* ta_helper_calloc(size_t n, size_t m) {
    void* volatile p = calloc(n, m);
    return p;
}

void* ta_helper_realloc(void* q, size_t n) {
    void* volatile p = realloc(q, n);
    return p;
}

int ta_helper_posix_memalign(void** out, size_t a, size_t n) {
    volatile int r = posix_memalign(out, a, n);
    return r;
}

void* ta_helper_aligned_alloc(size_t a, size_t n) {
    void* volatile p = aligned_alloc(a, n);
    return p;
}

void ta_helper_free(void* p) {
    void* volatile q = p;
    free(q);
    q = NULL;
}
