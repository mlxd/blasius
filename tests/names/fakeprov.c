/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file fakeprov.c
 * @brief A strong provider of the standard name: built as a static archive (a link order Bypass)
 *        and as a shared object (an LD_PRELOAD override).
 *
 * It answers 42 so a run says who computed it.
 */

/** @brief The standard cblas_ddot, answering 42 whatever the arguments. */
double cblas_ddot(const int n, const double* x, const int incx, const double* y, const int incy) {
    (void)n;
    (void)x;
    (void)incx;
    (void)y;
    (void)incy;
    return 42.0;
}
