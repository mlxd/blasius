// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_mkl_sparse_provider.cpp
 * @brief A stand-in for libmkl_rt's inspector-executor sparse API: the entry points the MKL Adapter
 *        looks up, which record what they receive and compute nothing.
 *
 * It lets test_sparse_mkl.cpp check, without oneMKL, which entry point the Adapter calls and with
 * what. These are the names that take 32-bit integers; a library of this file alone is an MKL from
 * before the 64-bit names. The entry points that the Adapter can do without exist for
 * double precision only.
 */
#include "test_mkl_sparse_provider.hpp"

int fake_mkl_mm_calls = 0;
std::int64_t fake_mkl_mm_sizes[3] = {0, 0, 0};
int fake_mkl_creates = 0;
int fake_mkl_live = 0;
int fake_mkl_optimizes = 0;
int fake_mkl_status = 0;
int fake_mkl_op = 0;
int fake_mkl_layout = 0;
std::int64_t fake_mkl_hint[2] = {0, 0};
const char* fake_mkl_last_call = "";
double fake_mkl_scalars[4] = {0.0, 0.0, 0.0, 0.0};
int fake_mkl_descr[3] = {0, 0, 0};
std::int64_t fake_mkl_created[4] = {0, 0, 0, 0};
std::int64_t fake_mkl_blocks[2] = {0, 0};
int fake_mkl_product[2] = {0, 0};

// NOLINTBEGIN(misc-use-internal-linkage,readability-non-const-parameter): a fixture shared library: these are its exported ABI, with oneMKL's signatures
extern "C" {

int mkl_sparse_s_create_csr(void** a, int /*base*/, int /*rows*/, int /*cols*/, int* /*rows_start*/, int* /*rows_end*/, int* /*col_ind*/,
                            float* /*values*/) {
    return fake_mkl::create("mkl_sparse_s_create_csr", a);
}
int mkl_sparse_s_mv(int op, float alpha, void* /*a*/, matrix_descr /*descr*/, const float* /*x*/, float beta, float* /*y*/) {
    return fake_mkl::mv("mkl_sparse_s_mv", op, alpha, beta);
}
int mkl_sparse_s_mm(int op, float alpha, void* /*a*/, matrix_descr /*descr*/, int layout, const float* /*x*/, int columns, int ldx,
                    float beta, float* /*y*/, int ldy) {
    return fake_mkl::mm("mkl_sparse_s_mm", op, alpha, layout, columns, ldx, beta, ldy);
}

int mkl_sparse_d_create_csr(void** a, int base, int rows, int cols, int* /*rows_start*/, int* /*rows_end*/, int* /*col_ind*/,
                            double* /*values*/) {
    return fake_mkl::create("mkl_sparse_d_create_csr", a, base, rows, cols);
}
int mkl_sparse_d_mv(int op, double alpha, void* /*a*/, matrix_descr descr, const double* /*x*/, double beta, double* /*y*/) {
    fake_mkl::recordDescr(descr);
    return fake_mkl::mv("mkl_sparse_d_mv", op, alpha, beta);
}
int mkl_sparse_d_mm(int op, double alpha, void* /*a*/, matrix_descr descr, int layout, const double* /*x*/, int columns, int ldx,
                    double beta, double* /*y*/, int ldy) {
    fake_mkl::recordDescr(descr);
    return fake_mkl::mm("mkl_sparse_d_mm", op, alpha, layout, columns, ldx, beta, ldy);
}

int mkl_sparse_c_create_csr(void** a, int /*base*/, int /*rows*/, int /*cols*/, int* /*rows_start*/, int* /*rows_end*/, int* /*col_ind*/,
                            FakeComplex8* /*values*/) {
    return fake_mkl::create("mkl_sparse_c_create_csr", a);
}
int mkl_sparse_c_mv(int op, FakeComplex8 alpha, void* /*a*/, matrix_descr /*descr*/, const FakeComplex8* /*x*/, FakeComplex8 beta,
                    FakeComplex8* /*y*/) {
    return fake_mkl::mv("mkl_sparse_c_mv", op, alpha, beta);
}
int mkl_sparse_c_mm(int op, FakeComplex8 alpha, void* /*a*/, matrix_descr /*descr*/, int layout, const FakeComplex8* /*x*/, int columns,
                    int ldx, FakeComplex8 beta, FakeComplex8* /*y*/, int ldy) {
    return fake_mkl::mm("mkl_sparse_c_mm", op, alpha, layout, columns, ldx, beta, ldy);
}

int mkl_sparse_z_create_csr(void** a, int /*base*/, int /*rows*/, int /*cols*/, int* /*rows_start*/, int* /*rows_end*/, int* /*col_ind*/,
                            FakeComplex16* /*values*/) {
    return fake_mkl::create("mkl_sparse_z_create_csr", a);
}
int mkl_sparse_z_mv(int op, FakeComplex16 alpha, void* /*a*/, matrix_descr /*descr*/, const FakeComplex16* /*x*/, FakeComplex16 beta,
                    FakeComplex16* /*y*/) {
    return fake_mkl::mv("mkl_sparse_z_mv", op, alpha, beta);
}
int mkl_sparse_z_mm(int op, FakeComplex16 alpha, void* /*a*/, matrix_descr /*descr*/, int layout, const FakeComplex16* /*x*/, int columns,
                    int ldx, FakeComplex16 beta, FakeComplex16* /*y*/, int ldy) {
    return fake_mkl::mm("mkl_sparse_z_mm", op, alpha, layout, columns, ldx, beta, ldy);
}

int mkl_sparse_destroy(void* a) { return fake_mkl::destroy(a); }
int mkl_sparse_optimize(void* /*a*/) { return fake_mkl::optimize("mkl_sparse_optimize"); }
int mkl_sparse_set_mv_hint(void* /*a*/, int op, matrix_descr /*descr*/, int expected_calls) {
    return fake_mkl::hint("mkl_sparse_set_mv_hint", op, 0, expected_calls);
}
int mkl_sparse_set_mm_hint(void* /*a*/, int op, matrix_descr /*descr*/, int layout, int dense_columns, int expected_calls) {
    fake_mkl_layout = layout;
    return fake_mkl::hint("mkl_sparse_set_mm_hint", op, dense_columns, expected_calls);
}

int mkl_sparse_d_create_csc(void** a, int base, int rows, int cols, int* /*cols_start*/, int* /*cols_end*/, int* /*row_ind*/,
                            double* /*values*/) {
    return fake_mkl::create("mkl_sparse_d_create_csc", a, base, rows, cols);
}
int mkl_sparse_d_create_coo(void** a, int base, int rows, int cols, int nnz, int* /*row_ind*/, int* /*col_ind*/, double* /*values*/) {
    return fake_mkl::create("mkl_sparse_d_create_coo", a, base, rows, cols, nnz);
}
int mkl_sparse_d_trsv(int op, double alpha, void* /*a*/, matrix_descr descr, const double* /*x*/, double* /*y*/) {
    return fake_mkl::solve("mkl_sparse_d_trsv", op, alpha, descr);
}
int mkl_sparse_d_trsm(int op, double alpha, void* /*a*/, matrix_descr descr, int layout, const double* /*x*/, int columns, int ldx,
                      double* /*y*/, int ldy) {
    fake_mkl_layout = layout;
    fake_mkl_mm_sizes[0] = columns;
    fake_mkl_mm_sizes[1] = ldx;
    fake_mkl_mm_sizes[2] = ldy;
    return fake_mkl::solve("mkl_sparse_d_trsm", op, alpha, descr);
}
int mkl_sparse_d_export_csr(void* /*a*/, int* base, int* rows, int* cols, int** rows_start, int** rows_end, int** col_ind,
                            double** values) {
    return fake_mkl::exportCsr("mkl_sparse_d_export_csr", base, rows, cols, rows_start, rows_end, col_ind, values);
}
int mkl_sparse_convert_csr(void* /*a*/, int op, void** made) {
    fake_mkl_op = op;
    return fake_mkl::create("mkl_sparse_convert_csr", made);
}
int mkl_sparse_set_sv_hint(void* /*a*/, int op, matrix_descr descr, int expected_calls) {
    fake_mkl::recordDescr(descr);
    return fake_mkl::hint("mkl_sparse_set_sv_hint", op, 0, expected_calls);
}
int mkl_sparse_set_sm_hint(void* /*a*/, int op, matrix_descr descr, int layout, int dense_columns, int expected_calls) {
    fake_mkl::recordDescr(descr);
    fake_mkl_layout = layout;
    return fake_mkl::hint("mkl_sparse_set_sm_hint", op, dense_columns, expected_calls);
}

int mkl_sparse_d_create_bsr(void** a, int base, int layout, int rows, int cols, int size, int* /*rows_start*/, int* /*rows_end*/,
                            int* /*col_ind*/, double* /*values*/) {
    fake_mkl_blocks[0] = layout;
    fake_mkl_blocks[1] = size;
    return fake_mkl::create("mkl_sparse_d_create_bsr", a, base, rows, cols);
}
int mkl_sparse_d_export_bsr(void* /*a*/, int* base, int* layout, int* rows, int* cols, int* size, int** rows_start, int** rows_end,
                            int** col_ind, double** values) {
    return fake_mkl::exportBsr("mkl_sparse_d_export_bsr", base, layout, rows, cols, size, rows_start, rows_end, col_ind, values);
}
int mkl_sparse_d_add(int op, void* /*a*/, double alpha, void* /*b*/, void** made) {
    fake_mkl_op = op;
    fake_mkl::recordScalar(&fake_mkl_scalars[0], alpha);
    return fake_mkl::create("mkl_sparse_d_add", made);
}
int mkl_sparse_sp2m(int op_a, matrix_descr descr_a, void* /*a*/, int op_b, matrix_descr /*descr_b*/, void* /*b*/, int request,
                    void** made) {
    return fake_mkl::sp2m("mkl_sparse_sp2m", op_a, descr_a, op_b, request, made);
}

} // extern "C"
// NOLINTEND(misc-use-internal-linkage,readability-non-const-parameter)
