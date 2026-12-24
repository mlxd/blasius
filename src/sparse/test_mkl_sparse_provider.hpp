// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_mkl_sparse_provider.hpp
 * @brief What the two halves of the stand-in MKL share: the record of the last call, and the bodies
 *        of its entry points for any datatype and integer width.
 *
 * test_mkl_sparse_provider.cpp has the plain names, test_mkl_sparse_provider_64.cpp the `_64` ones.
 */
#ifndef BLASIUS_SPARSE_TEST_MKL_SPARSE_PROVIDER_HPP
#define BLASIUS_SPARSE_TEST_MKL_SPARSE_PROVIDER_HPP
#include <cstdint>

// NOLINTBEGIN(misc-use-internal-linkage,readability-identifier-naming): a fixture shared library's exported names, with oneMKL's signatures

/** @brief MKL_Complex8 and MKL_Complex16. */
struct FakeComplex8 {
    float real;
    float imag;
};
struct FakeComplex16 {
    double real;
    double imag;
};

/** @brief `struct matrix_descr`. */
struct matrix_descr {
    int type;
    int mode;
    int diag;
};

extern "C" {
/** Calls of mkl_sparse_?_mm since the library was opened. */
extern int fake_mkl_mm_calls;
/** What the last mkl_sparse_?_mm call received: columns, ldb, ldc. */
extern std::int64_t fake_mkl_mm_sizes[3];
/** Handles created since the library was opened, and those not yet destroyed. */
extern int fake_mkl_creates;
extern int fake_mkl_live;
/** Calls of mkl_sparse_optimize. */
extern int fake_mkl_optimizes;
/** What every call but mkl_sparse_destroy returns: a test sets it (0 is success). */
extern int fake_mkl_status;
/** The operation and the layout of the last product or hint. */
extern int fake_mkl_op;
extern int fake_mkl_layout;
/** The last hint's dense columns (0 for a vector) and expected calls. */
extern std::int64_t fake_mkl_hint[2];
/** The name of the last entry point called, mkl_sparse_destroy aside. */
extern const char* fake_mkl_last_call;
/** The last operation's alpha and, for a product, its beta, each as real and imaginary part. */
extern double fake_mkl_scalars[4];
/** The matrix_descr of the last operation or hint: type, mode, diag. */
extern int fake_mkl_descr[3];
/** What the last create received: base, rows, cols, and nnz for COO (else -1). */
extern std::int64_t fake_mkl_created[4];
/** The block layout and the block size of the last BSR matrix created. */
extern std::int64_t fake_mkl_blocks[2];
/** The last product of two sparse matrices: the second operation, and the request. */
extern int fake_mkl_product[2];
}

/** @brief What the entry points do: record what they receive, and compute nothing. */
namespace fake_mkl {

inline int the_matrix;

/** @brief Record a product's scalar at @p at. */
template <class Scalar>
void recordScalar(double* at, Scalar s) {
    if constexpr (requires { s.imag; }) {
        at[0] = s.real;
        at[1] = s.imag;
    } else {
        at[0] = s;
        at[1] = 0.0;
    }
}

inline int create(const char* name, void** a, int base = 0, std::int64_t rows = 0, std::int64_t cols = 0, std::int64_t nnz = -1) {
    fake_mkl_last_call = name;
    fake_mkl_created[0] = base;
    fake_mkl_created[1] = rows;
    fake_mkl_created[2] = cols;
    fake_mkl_created[3] = nnz;
    if (fake_mkl_status != 0) { return fake_mkl_status; }
    ++fake_mkl_creates;
    ++fake_mkl_live;
    *a = &the_matrix;
    return 0;
}

inline int destroy(const void* a) {
    if (a != &the_matrix) { return 1; }
    --fake_mkl_live;
    return 0;
}

/** @brief Record @p d, for the calls that take one. */
inline void recordDescr(const matrix_descr& d) {
    fake_mkl_descr[0] = d.type;
    fake_mkl_descr[1] = d.mode;
    fake_mkl_descr[2] = d.diag;
}

inline int hint(const char* name, int op, std::int64_t dense_columns, std::int64_t expected_calls) {
    fake_mkl_last_call = name;
    fake_mkl_op = op;
    fake_mkl_hint[0] = dense_columns;
    fake_mkl_hint[1] = expected_calls;
    return fake_mkl_status;
}

inline int optimize(const char* name) {
    fake_mkl_last_call = name;
    ++fake_mkl_optimizes;
    return fake_mkl_status;
}

template <class Scalar>
int mv(const char* name, int op, Scalar alpha, Scalar beta) {
    fake_mkl_last_call = name;
    fake_mkl_op = op;
    recordScalar(&fake_mkl_scalars[0], alpha);
    recordScalar(&fake_mkl_scalars[2], beta);
    return fake_mkl_status;
}

template <class Scalar>
int mm(const char* name, int op, Scalar alpha, int layout, std::int64_t columns, std::int64_t ldx, Scalar beta, std::int64_t ldy) {
    ++fake_mkl_mm_calls;
    fake_mkl_layout = layout;
    fake_mkl_mm_sizes[0] = columns;
    fake_mkl_mm_sizes[1] = ldx;
    fake_mkl_mm_sizes[2] = ldy;
    return mv(name, op, alpha, beta);
}

/** @brief trsv and trsm: a product's record, without a beta. */
template <class Scalar>
int solve(const char* name, int op, Scalar alpha, const matrix_descr& descr) {
    recordDescr(descr);
    return mv(name, op, alpha, Scalar{});
}

/** @brief What every converted matrix holds: 9 in the one place of a 1x1 matrix, one-based. */
template <class Index>
int exportCsr(const char* name, int* base, Index* rows, Index* cols, Index** starts, Index** ends, Index** indices, double** values) {
    static Index offsets[2] = {1, 2};
    static Index index = 1;
    static double value = 9.0;
    fake_mkl_last_call = name;
    *base = 1;
    *rows = *cols = 1;
    *starts = &offsets[0];
    *ends = &offsets[1];
    *indices = &index;
    *values = &value;
    return fake_mkl_status;
}

/** @brief As exportCsr(): one block by columns, [1 3; 2 4], one-based. */
template <class Index>
int exportBsr(const char* name, int* base, int* layout, Index* rows, Index* cols, Index* size, Index** starts, Index** ends,
              Index** indices, double** values) {
    static double block[4] = {1.0, 2.0, 3.0, 4.0};
    const int st = exportCsr(name, base, rows, cols, starts, ends, indices, values);
    *layout = 102;
    *size = 2;
    *values = &block[0];
    return st;
}

/** @brief The product of two sparse matrices. */
inline int sp2m(const char* name, int op_a, const matrix_descr& descr, int op_b, int request, void** made) {
    fake_mkl_op = op_a;
    recordDescr(descr);
    fake_mkl_product[0] = op_b;
    fake_mkl_product[1] = request;
    return create(name, made);
}

} // namespace fake_mkl

// NOLINTEND(misc-use-internal-linkage,readability-identifier-naming)

#endif // BLASIUS_SPARSE_TEST_MKL_SPARSE_PROVIDER_HPP
