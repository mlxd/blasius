/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file consumer_override.c
 * @brief A shared object that references a standard name, so linking it needs libblasius_override
 *        (-lblasius_override).
 *
 * Only the address is taken: the test checks that the libraries load, not that
 * a BLAS call dispatches.
 */

/** @brief The standard cblas_ddot, which libblasius_override provides. */
double cblas_ddot(int n, const double* x, int incx, const double* y, int incy);
typedef double (*ddot_fn)(int, const double*, int, const double*, int);
const char* consumer_call(void) {
    volatile ddot_fn fn = &cblas_ddot;
    return fn ? "override" : "null";
}
