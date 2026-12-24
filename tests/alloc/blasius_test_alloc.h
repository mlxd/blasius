/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_test_alloc.h
 * @brief Control and inspection API of the BLASius test allocator (libblasius_test_alloc.so, test
 *        tree only, never installed).
 *
 * The allocator is loaded with LD_PRELOAD. Test programs reach this API
 * through weak references, so a program that includes this header still
 * links and runs when the allocator is not preloaded: check
 * blasius_ta_active() first.
 */
#ifndef BLASIUS_TEST_ALLOC_H
#define BLASIUS_TEST_ALLOC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The longest library name a blasius_ta_libstats holds. */
#define BLASIUS_TA_NAME_LEN 256

/** @brief What the allocator counted for one calling library. */
typedef struct blasius_ta_libstats {
    char name[BLASIUS_TA_NAME_LEN]; /**< path of the calling library */
    uint64_t allocs;                /**< allocation calls made by this library */
    uint64_t frees;                 /**< free calls made by this library */
    uint64_t alloc_bytes;           /**< bytes requested by those allocation calls */
    uint64_t free_bytes;            /**< bytes (as requested) of the blocks it freed */
    uint64_t cross_frees;           /**< frees of blocks another library allocated */
    uint64_t live_blocks;           /**< blocks this library allocated, still live */
    uint64_t live_bytes;            /**< requested bytes of those blocks */
} blasius_ta_libstats;

/**
 * @brief Number of libraries seen so far (index 0 is the allocator's own "[internal]" bucket, index
 *        1 is "[unknown]").
 */
extern size_t blasius_ta_nlibs(void) __attribute__((weak));
/**
 * @brief Copy the stats of library i.
 *
 * Returns 0, or -1 if i is out of range.
 */
extern int blasius_ta_lib(size_t i, blasius_ta_libstats* out) __attribute__((weak));
/**
 * @brief Find the first library whose file name (basename) contains substr.
 *
 * Returns 0, or -1 if none has called the allocator yet.
 */
extern int blasius_ta_find(const char* substr, blasius_ta_libstats* out) __attribute__((weak));
/** @brief Zero the call, byte and cross-free counters; live counts are kept. */
extern void blasius_ta_reset(void) __attribute__((weak));
/**
 * @brief Arm failure injection: the n-th allocation from now on (counting only calls by libraries
 *        whose basename contains lib_substr, or all libraries when lib_substr is NULL or empty)
 *        returns NULL with ENOMEM (posix_memalign returns ENOMEM).
 *
 * One shot. n == 0 disarms.
 */
extern void blasius_ta_fail_nth(uint64_t n, const char* lib_substr) __attribute__((weak));
/** @brief Number of allocations failed by injection so far. */
extern uint64_t blasius_ta_failures(void) __attribute__((weak));

/** @brief Non-zero when the allocator is preloaded. */
static inline int blasius_ta_active(void) { return blasius_ta_nlibs != NULL; }

#ifdef __cplusplus
}
#endif

#endif /* BLASIUS_TEST_ALLOC_H */
