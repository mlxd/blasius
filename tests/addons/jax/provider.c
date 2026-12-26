/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file provider.c
 * @brief Fixture provider for the JAX tests: a dpotrf that nobody can mistake for a real one.
 *
 * It stores 7 times the identity and counts its calls. BLASius looks for dgetrf to see whether a
 * provider has any LAPACK, so there is one too, which reports an error. All that is missing comes
 * from the Shipped baseline. Names: jxt_dpotrf_ (LP64) and jxt_dpotrf_64_ (ILP64).
 */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

static atomic_long calls;

long jxt_calls(void) { return atomic_load(&calls); }

/* NOLINTBEGIN(bugprone-macro-parentheses): INT is a type */
#define DPOTRF(NAME, INT)                                                                                 \
    void NAME(const char* uplo, const INT* n, double* a, const INT* lda, INT* info, size_t uplo_length) { \
        (void)uplo, (void)uplo_length;                                                                    \
        for (INT j = 0; j < *n; ++j)                                                                      \
            for (INT i = 0; i < *n; ++i)                                                                  \
                a[((ptrdiff_t)j * *lda) + i] = i == j ? 7.0 : 0.0;                                        \
        *info = 0;                                                                                        \
        atomic_fetch_add(&calls, 1);                                                                      \
    }

#define DGETRF(NAME, INT)                                                                      \
    void NAME(const INT* m, const INT* n, double* a, const INT* lda, INT* pivots, INT* info) { \
        (void)m, (void)n, (void)a, (void)lda, (void)pivots;                                    \
        *info = 1;                                                                             \
    }

DPOTRF(jxt_dpotrf_, int32_t)
DPOTRF(jxt_dpotrf_64_, int64_t)
DGETRF(jxt_dgetrf_, int32_t)
DGETRF(jxt_dgetrf_64_, int64_t)
/* NOLINTEND(bugprone-macro-parentheses) */
