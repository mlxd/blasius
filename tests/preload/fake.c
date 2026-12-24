/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file fake.c
 * @brief A fake provider for the `preload` source tests, built in several shapes
 *        from this one file:
 *
 *   FAKE_TAG    its answers: cblas_ddot(n, ...) returns FAKE_TAG * 1000 + n
 *   FAKE_INT    the index type of its plain names: int (LP64, the default) or
 *               long long (a plain-named ILP64 provider)
 *   FAKE_PLAIN  define plain `cblas_ddot` (default 1)
 *   FAKE_64     also define `cblas_ddot_64` (64-bit integers), returning
 *               FAKE_TAG * 1000 + 100 + n, as a provider serving ILP64 under
 *               `_64` names does
 *   FAKE_NONE   define no dense name at all (an allocator-like preload)
 *
 * It has no LAPACKE: every LAPACKE routine is a Gap.
 */
#ifndef FAKE_TAG
#define FAKE_TAG 4
#endif
#ifndef FAKE_INT
#define FAKE_INT int
#endif
#ifndef FAKE_PLAIN
#define FAKE_PLAIN 1
#endif

#if defined(FAKE_NONE)
int preload_fake_marker(void);
int preload_fake_marker(void) { return FAKE_TAG; }
#else
#if FAKE_PLAIN
double cblas_ddot(const FAKE_INT n, const double* x, const FAKE_INT incx, const double* y, const FAKE_INT incy);
double cblas_ddot(const FAKE_INT n, const double* x, const FAKE_INT incx, const double* y, const FAKE_INT incy) {
    (void)x, (void)incx, (void)y, (void)incy;
    return FAKE_TAG * 1000.0 + (double)n;
}
#endif
#if defined(FAKE_64)
double cblas_ddot_64(const long long n, const double* x, const long long incx, const double* y, const long long incy);
double cblas_ddot_64(const long long n, const double* x, const long long incx, const double* y, const long long incy) {
    (void)x, (void)incx, (void)y, (void)incy;
    return FAKE_TAG * 1000.0 + 100.0 + (double)n;
}
#endif
#endif
