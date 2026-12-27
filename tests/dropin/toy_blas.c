/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file toy_blas.c
 * @brief Stand-ins for a distribution's libraries, in the shape of the reference build:
 *
 *   libblas.so.3 (TOY_BLAS)   ddot_, cblas_ddot, and own_extra_, a name BLASius does not have
 *   libtoy_cblas.so           cblas_ddot only, which calls the ddot_ of the libblas.so.3 it is given
 *
 * ddot answers 100 times the dot product, so the result says who computed it. Its arguments aren't const,
 * as in Fortran's declaration, because the tests call this ddot_ and BLASius's through one pointer type.
 */
double ddot_(int* n, double* x, int* incx, double* y, int* incy);

#ifdef TOY_BLAS
double ddot_(int* n, double* x, int* incx, double* y, int* incy) {
    double sum = 0.0;
    for (int i = 0; i < *n; ++i) {
        sum += x[i * *incx] * y[i * *incy];
    }
    return 100.0 * sum;
}

/** @brief The extra name's prototype: a library has names that no table of BLASius lists. */
int own_extra_(void);
int own_extra_(void) { return 7; }
#endif

double cblas_ddot(int n, const double* x, int incx, const double* y, int incy);
double cblas_ddot(int n, const double* x, int incx, const double* y, int incy) { return ddot_(&n, (double*)x, &incx, (double*)y, &incy); }
