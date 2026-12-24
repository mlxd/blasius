// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_mkl_sparse_provider_64.cpp
 * @brief The stand-in MKL's entry points that take 64-bit integers, as in every recent oneMKL
 *        beside the plain names.
 *
 * @see test_mkl_sparse_provider.cpp
 */
#include "test_mkl_sparse_provider.hpp"

// NOLINTBEGIN(misc-use-internal-linkage,readability-non-const-parameter): a fixture shared library: these are its exported ABI, with oneMKL's signatures
extern "C" {

int mkl_sparse_s_create_csr_64(void** a, int /*base*/, std::int64_t /*rows*/, std::int64_t /*cols*/, std::int64_t* /*rows_start*/,
                               std::int64_t* /*rows_end*/, std::int64_t* /*col_ind*/, float* /*values*/) {
    return fake_mkl::create("mkl_sparse_s_create_csr_64", a);
}
int mkl_sparse_s_mv_64(int op, float alpha, void* /*a*/, matrix_descr /*descr*/, const float* /*x*/, float beta, float* /*y*/) {
    return fake_mkl::mv("mkl_sparse_s_mv_64", op, alpha, beta);
}
int mkl_sparse_s_mm_64(int op, float alpha, void* /*a*/, matrix_descr /*descr*/, int layout, const float* /*x*/, std::int64_t columns,
                       std::int64_t ldx, float beta, float* /*y*/, std::int64_t ldy) {
    return fake_mkl::mm("mkl_sparse_s_mm_64", op, alpha, layout, columns, ldx, beta, ldy);
}

int mkl_sparse_d_create_csr_64(void** a, int base, std::int64_t rows, std::int64_t cols, std::int64_t* /*rows_start*/,
                               std::int64_t* /*rows_end*/, std::int64_t* /*col_ind*/, double* /*values*/) {
    return fake_mkl::create("mkl_sparse_d_create_csr_64", a, base, rows, cols);
}
int mkl_sparse_d_mv_64(int op, double alpha, void* /*a*/, matrix_descr descr, const double* /*x*/, double beta, double* /*y*/) {
    fake_mkl::recordDescr(descr);
    return fake_mkl::mv("mkl_sparse_d_mv_64", op, alpha, beta);
}
int mkl_sparse_d_mm_64(int op, double alpha, void* /*a*/, matrix_descr descr, int layout, const double* /*x*/, std::int64_t columns,
                       std::int64_t ldx, double beta, double* /*y*/, std::int64_t ldy) {
    fake_mkl::recordDescr(descr);
    return fake_mkl::mm("mkl_sparse_d_mm_64", op, alpha, layout, columns, ldx, beta, ldy);
}

int mkl_sparse_c_create_csr_64(void** a, int /*base*/, std::int64_t /*rows*/, std::int64_t /*cols*/, std::int64_t* /*rows_start*/,
                               std::int64_t* /*rows_end*/, std::int64_t* /*col_ind*/, FakeComplex8* /*values*/) {
    return fake_mkl::create("mkl_sparse_c_create_csr_64", a);
}
int mkl_sparse_c_mv_64(int op, FakeComplex8 alpha, void* /*a*/, matrix_descr /*descr*/, const FakeComplex8* /*x*/, FakeComplex8 beta,
                       FakeComplex8* /*y*/) {
    return fake_mkl::mv("mkl_sparse_c_mv_64", op, alpha, beta);
}
int mkl_sparse_c_mm_64(int op, FakeComplex8 alpha, void* /*a*/, matrix_descr /*descr*/, int layout, const FakeComplex8* /*x*/,
                       std::int64_t columns, std::int64_t ldx, FakeComplex8 beta, FakeComplex8* /*y*/, std::int64_t ldy) {
    return fake_mkl::mm("mkl_sparse_c_mm_64", op, alpha, layout, columns, ldx, beta, ldy);
}

int mkl_sparse_z_create_csr_64(void** a, int /*base*/, std::int64_t /*rows*/, std::int64_t /*cols*/, std::int64_t* /*rows_start*/,
                               std::int64_t* /*rows_end*/, std::int64_t* /*col_ind*/, FakeComplex16* /*values*/) {
    return fake_mkl::create("mkl_sparse_z_create_csr_64", a);
}
int mkl_sparse_z_mv_64(int op, FakeComplex16 alpha, void* /*a*/, matrix_descr /*descr*/, const FakeComplex16* /*x*/, FakeComplex16 beta,
                       FakeComplex16* /*y*/) {
    return fake_mkl::mv("mkl_sparse_z_mv_64", op, alpha, beta);
}
int mkl_sparse_z_mm_64(int op, FakeComplex16 alpha, void* /*a*/, matrix_descr /*descr*/, int layout, const FakeComplex16* /*x*/,
                       std::int64_t columns, std::int64_t ldx, FakeComplex16 beta, FakeComplex16* /*y*/, std::int64_t ldy) {
    return fake_mkl::mm("mkl_sparse_z_mm_64", op, alpha, layout, columns, ldx, beta, ldy);
}

int mkl_sparse_destroy_64(void* a) { return fake_mkl::destroy(a); }
int mkl_sparse_optimize_64(void* /*a*/) { return fake_mkl::optimize("mkl_sparse_optimize_64"); }
int mkl_sparse_set_mv_hint_64(void* /*a*/, int op, matrix_descr /*descr*/, std::int64_t expected_calls) {
    return fake_mkl::hint("mkl_sparse_set_mv_hint_64", op, 0, expected_calls);
}
int mkl_sparse_set_mm_hint_64(void* /*a*/, int op, matrix_descr /*descr*/, int layout, std::int64_t dense_columns,
                              std::int64_t expected_calls) {
    fake_mkl_layout = layout;
    return fake_mkl::hint("mkl_sparse_set_mm_hint_64", op, dense_columns, expected_calls);
}

int mkl_sparse_d_create_csc_64(void** a, int base, std::int64_t rows, std::int64_t cols, std::int64_t* /*cols_start*/,
                               std::int64_t* /*cols_end*/, std::int64_t* /*row_ind*/, double* /*values*/) {
    return fake_mkl::create("mkl_sparse_d_create_csc_64", a, base, rows, cols);
}
int mkl_sparse_d_create_coo_64(void** a, int base, std::int64_t rows, std::int64_t cols, std::int64_t nnz, std::int64_t* /*row_ind*/,
                               std::int64_t* /*col_ind*/, double* /*values*/) {
    return fake_mkl::create("mkl_sparse_d_create_coo_64", a, base, rows, cols, nnz);
}
int mkl_sparse_d_trsv_64(int op, double alpha, void* /*a*/, matrix_descr descr, const double* /*x*/, double* /*y*/) {
    return fake_mkl::solve("mkl_sparse_d_trsv_64", op, alpha, descr);
}
int mkl_sparse_d_trsm_64(int op, double alpha, void* /*a*/, matrix_descr descr, int layout, const double* /*x*/, std::int64_t columns,
                         std::int64_t ldx, double* /*y*/, std::int64_t ldy) {
    fake_mkl_layout = layout;
    fake_mkl_mm_sizes[0] = columns;
    fake_mkl_mm_sizes[1] = ldx;
    fake_mkl_mm_sizes[2] = ldy;
    return fake_mkl::solve("mkl_sparse_d_trsm_64", op, alpha, descr);
}
int mkl_sparse_d_export_csr_64(void* /*a*/, int* base, std::int64_t* rows, std::int64_t* cols, std::int64_t** rows_start,
                               std::int64_t** rows_end, std::int64_t** col_ind, double** values) {
    return fake_mkl::exportCsr("mkl_sparse_d_export_csr_64", base, rows, cols, rows_start, rows_end, col_ind, values);
}
int mkl_sparse_convert_csr_64(void* /*a*/, int op, void** made) {
    fake_mkl_op = op;
    return fake_mkl::create("mkl_sparse_convert_csr_64", made);
}
int mkl_sparse_set_sv_hint_64(void* /*a*/, int op, matrix_descr descr, std::int64_t expected_calls) {
    fake_mkl::recordDescr(descr);
    return fake_mkl::hint("mkl_sparse_set_sv_hint_64", op, 0, expected_calls);
}
int mkl_sparse_set_sm_hint_64(void* /*a*/, int op, matrix_descr descr, int layout, std::int64_t dense_columns,
                              std::int64_t expected_calls) {
    fake_mkl::recordDescr(descr);
    fake_mkl_layout = layout;
    return fake_mkl::hint("mkl_sparse_set_sm_hint_64", op, dense_columns, expected_calls);
}

int mkl_sparse_d_create_bsr_64(void** a, int base, int layout, std::int64_t rows, std::int64_t cols, std::int64_t size,
                               std::int64_t* /*rows_start*/, std::int64_t* /*rows_end*/, std::int64_t* /*col_ind*/, double* /*values*/) {
    fake_mkl_blocks[0] = layout;
    fake_mkl_blocks[1] = size;
    return fake_mkl::create("mkl_sparse_d_create_bsr_64", a, base, rows, cols);
}
int mkl_sparse_d_export_bsr_64(void* /*a*/, int* base, int* layout, std::int64_t* rows, std::int64_t* cols, std::int64_t* size,
                               std::int64_t** rows_start, std::int64_t** rows_end, std::int64_t** col_ind, double** values) {
    return fake_mkl::exportBsr("mkl_sparse_d_export_bsr_64", base, layout, rows, cols, size, rows_start, rows_end, col_ind, values);
}
int mkl_sparse_d_add_64(int op, void* /*a*/, double alpha, void* /*b*/, void** made) {
    fake_mkl_op = op;
    fake_mkl::recordScalar(&fake_mkl_scalars[0], alpha);
    return fake_mkl::create("mkl_sparse_d_add_64", made);
}
int mkl_sparse_sp2m_64(int op_a, matrix_descr descr_a, void* /*a*/, int op_b, matrix_descr /*descr_b*/, void* /*b*/, int request,
                       void** made) {
    return fake_mkl::sp2m("mkl_sparse_sp2m_64", op_a, descr_a, op_b, request, made);
}

} // extern "C"
// NOLINTEND(misc-use-internal-linkage,readability-non-const-parameter)
