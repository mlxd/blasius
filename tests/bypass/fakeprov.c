/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file fakeprov.c
 * @brief A provider that defines one standard name under its own name, so the loader can bind a
 *        Consumer's reference to it: an LD_PRELOAD, or a library ahead of BLASius on a Consumer's
 *        link line.
 *
 * Built twice: FAKE_ILP64 defines cblas_ddot_64 (64-bit integers), otherwise
 * cblas_ddot. Its answer says who computed it: 42 for LP64, 64 for ILP64.
 */
#ifdef FAKE_ILP64
double cblas_ddot_64(const long long n, const double* x, const long long incx, const double* y, const long long incy) {
    (void)n, (void)x, (void)incx, (void)y, (void)incy;
    return 64.0;
}
#else
double cblas_ddot(const int n, const double* x, const int incx, const double* y, const int incy) {
    (void)n, (void)x, (void)incx, (void)y, (void)incy;
    return 42.0;
}
#endif
