/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file fake_blasius.c
 * @brief Stand-in for the symbols a header-test object may reference, each returning a sentinel
 *        that names which symbol was bound:
 *
 *   blasius_cblas_ddot / blasius_LAPACKE_dgesv / blasius_cblas_idamax        1  (prefixed LP64)
 *   the same with _64                                                        2  (prefixed ILP64)
 *   cblas_ddot / LAPACKE_dgesv / cblas_idamax                                3  (plain)
 *   the same with _64                                                        4  (plain, 64 suffix)
 *
 * Definitions use `long long` for 64-bit indices and never include blasius.h,
 * so a wrong binding in the header cannot be hidden by a matching prototype
 * here: only the symbol name decides what a call reaches.
 */
#include <stddef.h>

#define DEFINE(prefix, suffix, idx, tag)                                                                                \
    double prefix##cblas_ddot##suffix(idx n, const double* x, idx incx, const double* y, idx incy) {                    \
        (void)n;                                                                                                        \
        (void)x;                                                                                                        \
        (void)incx;                                                                                                     \
        (void)y;                                                                                                        \
        (void)incy;                                                                                                     \
        return tag;                                                                                                     \
    }                                                                                                                   \
    size_t prefix##cblas_idamax##suffix(idx n, const double* x, idx incx) {                                             \
        (void)n;                                                                                                        \
        (void)x;                                                                                                        \
        (void)incx;                                                                                                     \
        return tag;                                                                                                     \
    }                                                                                                                   \
    idx prefix##LAPACKE_dgesv##suffix(int layout, idx n, idx nrhs, double* a, idx lda, idx* ipiv, double* b, idx ldb) { \
        (void)layout;                                                                                                   \
        (void)n;                                                                                                        \
        (void)nrhs;                                                                                                     \
        (void)a;                                                                                                        \
        (void)lda;                                                                                                      \
        (void)ipiv;                                                                                                     \
        (void)b;                                                                                                        \
        (void)ldb;                                                                                                      \
        return tag;                                                                                                     \
    }

DEFINE(blasius_, , int, 1)
DEFINE(blasius_, _64, long long, 2)
DEFINE(, , int, 3)
DEFINE(, _64, long long, 4)
