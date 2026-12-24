// SPDX-License-Identifier: Apache-2.0
/**
 * @file sparse_csr.c
 * @brief Example 3 — the sparse surface.
 *
 * Sparse is deliberately not part of the dense dispatch machinery: there is no
 * cross-vendor sparse reference header to dispatch over, so BLASius owns this
 * interface and maps it onto providers (built-in reference; oneMKL
 * inspector-executor when BLASIUS_SPARSE_PROVIDER=mkl). Because the API is
 * BLASius-owned it has a real error channel — every call returns a status,
 * unlike the CBLAS surface, which can only abort.
 *
 * Matrices are zero-copy views: the index/value arrays must outlive the handle,
 * and a change to the values is announced with blasius_sparse_values_changed().
 */
#include <math.h>
#include <stdio.h>

#include <blasius/blasius_sparse.h>

#define CHECK(call)                                                                \
    do {                                                                           \
        const blasius_sparse_status st_ = (call);                                  \
        if (st_ != BLASIUS_SPARSE_OK) {                                            \
            fprintf(stderr, "%s: %s\n", #call, blasius_sparse_status_string(st_)); \
            return 1;                                                              \
        }                                                                          \
    } while (0)

static int expect(const char* what, double got, double want) {
    const int ok = fabs(got - want) < 1e-9;
    printf("  %-16s %8.3f (expected %6.3f) %s\n", what, got, want, ok ? "ok" : "MISMATCH");
    return !ok;
}

int main(void) {
    printf("sparse provider: %s\n\n", blasius_sparse_provider_name(BLASIUS_WIDTH_LP64));

    /*  A = [ 1 0 2 ]
     *      [ 0 3 0 ]   zero-based CSR
     *      [ 4 0 5 ]                     */
    const int row_ptr[] = {0, 2, 3, 5};
    const int col_ind[] = {0, 2, 1, 0, 2};
    double values[] = {1, 2, 3, 4, 5};

    blasius_sparse_mat* a = NULL;
    CHECK(blasius_sparse_create_csr_d(&a, 3, 3, 5, row_ptr, col_ind, values));

    int failures = 0;

    /* y = A x, with x = (1, 2, 3) -> (7, 6, 19). */
    const double x[3] = {1, 2, 3};
    double y[3] = {0};
    CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, a, x, 0.0, y));
    puts("SpMV  y = A x");
    failures += expect("y[0]", y[0], 7.0);
    failures += expect("y[1]", y[1], 6.0);
    failures += expect("y[2]", y[2], 19.0);

    /* y = A^T x -> (13, 6, 17); transpose costs nothing extra in CSR. */
    CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_TRANS, 1.0, a, x, 0.0, y));
    puts("SpMV  y = A^T x");
    failures += expect("y[0]", y[0], 13.0);
    failures += expect("y[2]", y[2], 17.0);

    /* C(3x2) = A * B(3x2), B row-major = [[1,2],[3,4],[5,6]]. */
    const double b[6] = {1, 2, 3, 4, 5, 6};
    double c[6] = {0};
    CHECK(blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, a, b, 2, 2, 0.0, c, 2));
    puts("SpMM  C = A B");
    failures += expect("C[0][0]", c[0], 11.0); /* 1*1 + 2*5 */
    failures += expect("C[1][1]", c[3], 12.0); /* 3*4       */
    failures += expect("C[2][0]", c[4], 29.0); /* 4*1 + 5*5 */

    /* Many calls to come: the provider may prepare for them. */
    blasius_sparse_hint hint = {0};
    hint.task = BLASIUS_SPARSE_TASK_SPMV;
    hint.op = BLASIUS_SPARSE_NO_TRANS;
    hint.expected_calls = 1000;
    CHECK(blasius_sparse_optimize(a, &hint));

    /* New values in the same structure: change the array, then say so. */
    values[2] = 30;
    CHECK(blasius_sparse_values_changed(a));
    CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, a, x, 0.0, y));
    puts("SpMV  y = A x, A[1][1] = 30");
    failures += expect("y[1]", y[1], 60.0);

    printf("\nbound to %s, last operation run by %s\n", blasius_sparse_matrix_provider_name(a),
           blasius_sparse_matrix_last_provider_name(a));
    blasius_sparse_destroy(a);

    /* The same matrix from a descriptor, the form every format and datatype shares. */
    blasius_sparse_desc desc = {0}; /* CSR, 32-bit indices, zero-based, general */
    desc.dtype = BLASIUS_SPARSE_DTYPE_D;
    desc.rows = 3;
    desc.cols = 3;
    desc.nnz = 5;
    desc.offsets = row_ptr;
    desc.indices = col_ind;
    desc.values = values;
    blasius_sparse_mat* same = NULL;
    CHECK(blasius_sparse_create(&same, &desc));
    CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, same, x, 0.0, y));
    puts("SpMV  through a descriptor");
    failures += expect("y[1]", y[1], 60.0);
    blasius_sparse_destroy(same);

    /* The error channel is real: a null operand is reported, not fatal. */
    const blasius_sparse_status bad = blasius_sparse_create_csr_d(NULL, 3, 3, 5, row_ptr, col_ind, values);
    printf("\nnull-handle create -> %s\n", blasius_sparse_status_string(bad));
    failures += (bad != BLASIUS_SPARSE_INVALID_ARG);

    printf("%s\n", failures ? "FAILED" : "all checks passed");
    return failures != 0;
}
