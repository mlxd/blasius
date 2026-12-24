/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file module_blas.c
 * @brief Stand-ins for the libraries the modules of wheel_module.c are linked to. Their answers are
 *        wrong on purpose: 100 for each.
 *
 *   BLAS_WHEEL   the OpenBLAS inside a wheel. Its dnrm2 calls its own ddot by name, as the real one
 *                calls itself
 *   BLAS_PLAIN   a libblas: Fortran names
 *   BLAS_CPLAIN  a libcblas over that libblas: each C name calls the Fortran one
 *   BLAS_HELPER  a library of the same package that has nothing to do with BLAS
 */
#include <stdint.h>

#if defined(BLAS_WHEEL)
double scipy_ddot_(const int32_t* n, const double* x, const int32_t* incx, const double* y, const int32_t* incy) {
    (void)n, (void)x, (void)incx, (void)y, (void)incy;
    return 100.0;
}
double scipy_dnrm2_(const int32_t* n, const double* x, const int32_t* incx) { return scipy_ddot_(n, x, incx, x, incx); }
double scipy_cblas_ddot64_(int64_t n, const double* x, int64_t incx, const double* y, int64_t incy) {
    (void)n, (void)x, (void)incx, (void)y, (void)incy;
    return 100.0;
}
double scipy_dnewroutine_(const double* x) {
    (void)x;
    return 100.0;
}
void scipy_openblas_set_num_threads(int n) { (void)n; }
#elif defined(BLAS_PLAIN)
double ddot_(const int32_t* n, const double* x, const int32_t* incx, const double* y, const int32_t* incy) {
    (void)n, (void)x, (void)incx, (void)y, (void)incy;
    return 100.0;
}
#elif defined(BLAS_CPLAIN)
double ddot_(const int32_t* n, const double* x, const int32_t* incx, const double* y, const int32_t* incy);
double cblas_ddot(int32_t n, const double* x, int32_t incx, const double* y, int32_t incy) { return ddot_(&n, x, &incx, y, &incy); }
#elif defined(BLAS_HELPER)
int scipy_helper_answer(void) { return 0; }
#else
#error "say which library: BLAS_WHEEL, BLAS_PLAIN, BLAS_CPLAIN or BLAS_HELPER"
#endif
