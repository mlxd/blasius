/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pp_override.c
 * @brief Stand-in for libblasius_override (ADR 0002): BLASius's plain standard names in global
 *        scope, forwarding to the prefixed stubs.
 *
 * With it loaded, a plain-named provider's internal calls can land back in
 * BLASius.
 */

/** @brief libblasius's prefixed stubs, the targets of the plain names below. */
extern double blasius_cblas_ddot(int n, const double* x, int incx, const double* y, int incy);
extern double blasius_cblas_dnrm2(int n, const double* x, int incx);

__attribute__((visibility("default"))) double cblas_ddot(int n, const double* x, int incx, const double* y, int incy) {
    return blasius_cblas_ddot(n, x, incx, y, incy);
}

__attribute__((visibility("default"))) double cblas_dnrm2(int n, const double* x, int incx) { return blasius_cblas_dnrm2(n, x, incx); }
