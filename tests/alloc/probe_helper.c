/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file probe_helper.c
 * @brief Helper library for the allocator unit tests.
 *
 * Its only job is to make allocator calls whose return address lies in this
 * library, so the test allocator attributes them to it. Built with sibling-call
 * optimisation off and every result passed through a compiler barrier: a tail
 * call would hand the caller's address to the allocator instead.
 */
#define _GNU_SOURCE
#include <malloc.h>
#include <stdlib.h>

#define KEEP(p) __asm__ volatile("" : "+r"(p)::"memory")

void* ta_helper_malloc(size_t n) {
    void* p = malloc(n);
    KEEP(p);
    return p;
}

void* ta_helper_calloc(size_t n, size_t m) {
    void* p = calloc(n, m);
    KEEP(p);
    return p;
}

void* ta_helper_realloc(void* q, size_t n) {
    void* p = realloc(q, n);
    KEEP(p);
    return p;
}

int ta_helper_posix_memalign(void** out, size_t a, size_t n) {
    int r = posix_memalign(out, a, n);
    KEEP(r);
    return r;
}

void* ta_helper_aligned_alloc(size_t a, size_t n) {
    void* p = aligned_alloc(a, n);
    KEEP(p);
    return p;
}

void ta_helper_free(void* p) {
    free(p);
    KEEP(p);
}
