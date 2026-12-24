/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file plain_consumer.c
 * @brief A program part that knows nothing of BLASius: it calls the standard
 *        `dgemm_` and `cblas_dgemm`, and needs the other library by soname, as
 *        NumPy built on FlexiBLAS or a package on libblastrampoline does.
 *
 * The two routines are declared here from the reference BLAS and CBLAS
 * interfaces. BLAS_INT is the index type; for `64_` names the routines are
 * renamed on the command line.
 */
#include <stddef.h>

/** @brief The reference BLAS dgemm, with the two hidden CHARACTER lengths. */
void dgemm_(const char* transa, const char* transb, const BLAS_INT* m, const BLAS_INT* n, const BLAS_INT* k, const double* alpha,
            const double* a, const BLAS_INT* lda, const double* b, const BLAS_INT* ldb, const double* beta, double* c, const BLAS_INT* ldc,
            size_t len_transa, size_t len_transb);

/** @brief The CBLAS dgemm; its enums travel as int. */
void cblas_dgemm(int layout, int transa, int transb, BLAS_INT m, BLAS_INT n, BLAS_INT k, double alpha, const double* a, BLAS_INT lda,
                 const double* b, BLAS_INT ldb, double beta, double* c, BLAS_INT ldc);

/** @brief C = A * B, both 2 by 2 and column-major, through `dgemm_`. */
void plain_fortran(const double* a, const double* b, double* c);
void plain_fortran(const double* a, const double* b, double* c) {
    const BLAS_INT n = 2;
    const double one = 1.0;
    const double zero = 0.0;
    dgemm_("N", "N", &n, &n, &n, &one, a, &n, b, &n, &zero, c, &n, 1, 1);
}

/** @brief The same through `cblas_dgemm`. */
void plain_cblas(const double* a, const double* b, double* c);
void plain_cblas(const double* a, const double* b, double* c) { cblas_dgemm(102, 111, 111, 2, 2, 2, 1.0, a, 2, b, 2, 0.0, c, 2); }
