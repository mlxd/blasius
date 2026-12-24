/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file fakefortran.c
 * @brief A strong provider of ddot_: always 42, so a caller can tell who answered.
 */
double ddot_(const int* n, const double* x, const int* incx, const double* y, const int* incy);
double ddot_(const int* n, const double* x, const int* incx, const double* y, const int* incy) {
    (void)n, (void)x, (void)incx, (void)y, (void)incy;
    return 42.0;
}
