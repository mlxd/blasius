/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file fake_baseline.c
 * @brief Baseline provider for the static link tests, so they need no Shipped
 *        baseline (they also run in a BLASIUS_BASELINE_LINK=none cross build under qemu).
 *
 * Plain names, LP64: cblas_ddot and cblas_dasum return 9000 plus the result.
 */

/** @brief ddot plus 9000, so a result says it came from this baseline. */
double cblas_ddot(int n, const double* x, int incx, const double* y, int incy) {
    double s = 0.0;
    for (int i = 0; i < n; ++i) {
        s += x[i * incx] * y[i * incy];
    }
    return 9000.0 + s;
}

double cblas_dasum(int n, const double* x, int incx) {
    double s = 0.0;
    for (int i = 0; i < n; ++i) {
        s += x[i * incx] < 0 ? -x[i * incx] : x[i * incx];
    }
    return 9000.0 + s;
}
