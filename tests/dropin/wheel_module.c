/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file wheel_module.c
 * @brief A stand-in for an extension module, which calls BLAS and doesn't know BLASius. Built once
 *        per set of names:
 *
 *   MODULE_WHEEL  as in the NumPy and SciPy wheels: scipy_ddot_ (32-bit integers) and
 *                 scipy_cblas_ddot64_ (64-bit integers)
 *   MODULE_NEW    scipy_ddot_, scipy_dnewroutine_, which BLASius doesn't have, and two scipy_ names
 *                 that are no BLAS call
 *   MODULE_PLAIN  as built by conda or a Linux distribution: ddot_ and cblas_ddot
 */
#include <stdint.h>

static const double kOnes[3] = {1.0, 1.0, 1.0};
static const int32_t kThree = 3;
static const int32_t kStep = 1;

#if defined(MODULE_WHEEL)
double scipy_ddot_(const int32_t* n, const double* x, const int32_t* incx, const double* y, const int32_t* incy);
double scipy_cblas_ddot64_(int64_t n, const double* x, int64_t incx, const double* y, int64_t incy);

double module_calls(void) { return scipy_ddot_(&kThree, kOnes, &kStep, kOnes, &kStep) + scipy_cblas_ddot64_(3, kOnes, 1, kOnes, 1); }
#elif defined(MODULE_NEW)
double scipy_ddot_(const int32_t* n, const double* x, const int32_t* incx, const double* y, const int32_t* incy);
double scipy_dnewroutine_(const double* x);
void scipy_openblas_set_num_threads(int n);
int scipy_helper_answer(void);

double module_calls(void) {
    scipy_openblas_set_num_threads(1);
    return scipy_ddot_(&kThree, kOnes, &kStep, kOnes, &kStep) + scipy_dnewroutine_(kOnes) + scipy_helper_answer();
}
#elif defined(MODULE_PLAIN)
double ddot_(const int32_t* n, const double* x, const int32_t* incx, const double* y, const int32_t* incy);
double cblas_ddot(int32_t n, const double* x, int32_t incx, const double* y, int32_t incy);

double module_calls(void) { return ddot_(&kThree, kOnes, &kStep, kOnes, &kStep) + cblas_ddot(3, kOnes, 1, kOnes, 1); }
#else
#error "say which names: MODULE_WHEEL, MODULE_NEW or MODULE_PLAIN"
#endif
