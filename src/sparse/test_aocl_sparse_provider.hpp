// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_aocl_sparse_provider.hpp
 * @brief A stand-in for AOCL-Sparse: the entry points the AOCL Adapter looks up, at the width the
 *        including file gives `aoclsparse_int`.
 *
 * It computes, with the reference provider's loops, so that the tests of the vendor libraries run on
 * it too. That is how the ILP64 path is tested, for which no library was at hand. It keeps the
 * library's habits that the Adapter works around: no COO and no triangular matrix times a dense
 * matrix, no CSC there either, no complex conjugate transpose of CSC, no real Hermitian matrix, an
 * old output that is read when beta is zero, and nothing for BSR but a general matrix with blocks by
 * columns times a vector.
 */
#ifndef BLASIUS_SPARSE_TEST_AOCL_SPARSE_PROVIDER_HPP
#define BLASIUS_SPARSE_TEST_AOCL_SPARSE_PROVIDER_HPP
#include <array>
#include <bit>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

#include "scalar_abi.hpp"
#include "sparse_adapter.hpp"

// NOLINTBEGIN(misc-use-internal-linkage,readability-identifier-naming): a fixture shared library's exported names

extern "C" {
/** Matrices and descriptors created since the library was opened and not destroyed. */
int fake_aocl_live = 0;
/** Matrices created. */
int fake_aocl_creates = 0;
/** Calls of aoclsparse_optimize. */
int fake_aocl_optimizes = 0;
/** What every operation returns instead of running, while it is not zero. */
int fake_aocl_status = 0;
/** The last count omp_set_num_threads() was called with: in a real library that is libgomp's. */
int fake_aocl_threads = 0;
/** The last hint's operation and expected calls. */
std::int64_t fake_aocl_hint[2] = {0, 0};
}

/** @brief The bodies of the entry points, for any datatype. */
namespace fake_aocl {

using namespace blasius::sparse;
using Int = aoclsparse_int;

constexpr int kSuccess = 0;
constexpr int kNotImplemented = 1;
constexpr int kInvalidValue = 5;

/** @brief `struct _aoclsparse_mat_descr`. */
struct Descr {
    int type{0};
    int fill{0};
    int diag{0};
    int base{0};
};

/** @brief `struct _aoclsparse_matrix`: the borrowed arrays, or a converted matrix's own. */
struct Matrix {
    MatrixView view;
    std::vector<Int> offsets;
    std::vector<Int> indices;
    std::vector<std::byte> own_values;
};

/** @brief The datatype member of @p T. */
template <class T>
constexpr Dtype dtypeOf() {
    if constexpr (std::is_same_v<T, float>) { return Dtype::s; }
    if constexpr (std::is_same_v<T, double>) { return Dtype::d; }
    return std::is_same_v<T, std::complex<float>> ? Dtype::c : Dtype::z;
}

/** @brief The C struct or number @p v as C++'s. */
template <class T>
T fromC(const typename ByValue<T>::type& v) {
    return std::bit_cast<T>(v);
}

inline Op opOf(int op) {
    if (op == 111) { return Op::no_trans; }
    return op == 112 ? Op::trans : Op::conj_trans;
}
inline Layout layoutOf(int order) { return order == 0 ? Layout::row_major : Layout::col_major; }

/** @brief @p m as @p d says to read it. */
inline MatrixView described(const Matrix& m, const Descr& d) {
    auto view = m.view;
    view.kind = std::array{Kind::general, Kind::symmetric, Kind::hermitian, Kind::triangular}.at(static_cast<std::size_t>(d.type));
    if (view.kind != Kind::general) {
        view.fill = d.fill == 0 ? Fill::lower : Fill::upper;
        view.diag = d.diag == 0 ? Diag::non_unit : Diag::unit;
    }
    return view;
}

template <class T>
int create(void** made, Format format, int base, Int m, Int n, Int nnz, const Int* offsets, const Int* indices, const T* values) {
    if (offsets == nullptr || indices == nullptr || values == nullptr) { return 2; }
    if (offsets[0] != base || offsets[format == Format::csr ? m : n] != nnz + base) { return kInvalidValue; }
    constexpr auto kWidth = std::is_same_v<Int, int> ? blasius::config::IndexWidth::LP64 : blasius::config::IndexWidth::ILP64;
    auto* const matrix = new Matrix{};
    matrix->view = {
        .rows = m,
        .cols = n,
        .nnz = nnz,
        .offsets = offsets,
        .indices = indices,
        .values = values,
        .dtype = dtypeOf<T>(),
        .width = kWidth,
        .index_width = kWidth,
        .format = format,
        .base = base,
    };
    *made = matrix;
    ++fake_aocl_creates;
    ++fake_aocl_live;
    return kSuccess;
}

/** @brief A square-block BSR matrix of @p m by @p n blocks. */
template <class T>
int createBsr(void** made, int base, int order, Int m, Int n, Int size, const Int* offsets, const Int* indices, const T* values) {
    if (offsets == nullptr) { return 2; }
    if (const int st = create(made, Format::csr, base, m, n, offsets[m] - base, offsets, indices, values); st != kSuccess) { return st; }
    auto& view = static_cast<Matrix*>(*made)->view;
    view.format = Format::bsr;
    view.rows = static_cast<long long>(m) * size;
    view.cols = static_cast<long long>(n) * size;
    view.block_rows = view.block_cols = static_cast<int>(size);
    view.block_layout = layoutOf(order);
    return kSuccess;
}

/** @brief Whether the library has no code for @p view at all. */
inline bool lacks(const MatrixView& view) { return view.kind == Kind::hermitian && (view.dtype == Dtype::s || view.dtype == Dtype::d); }

template <class T>
int mv(int op, const T* alpha, const void* a, const void* d, const T* x, const T* beta, T* y) {
    if (fake_aocl_status != 0) { return fake_aocl_status; }
    const auto view = described(*static_cast<const Matrix*>(a), *static_cast<const Descr*>(d));
    const bool plain = view.kind == Kind::general || view.kind == Kind::triangular;
    const bool conjugates = opOf(op) == Op::conj_trans && !std::is_floating_point_v<T>;
    if (lacks(view) || (view.format == Format::csc && plain && conjugates)) { return kNotImplemented; }
    if (view.format == Format::bsr && (view.kind != Kind::general || opOf(op) != Op::no_trans || view.block_layout != Layout::col_major)) {
        return kNotImplemented;
    }
    return ok(referenceProvider().spmv(opOf(op), alpha, view, nullptr, x, beta, y)) ? kSuccess : kInvalidValue;
}

template <class T>
int csrmm(int op, typename ByValue<T>::type alpha, const void* a, const void* d, int order, const T* b, Int n, Int ldb,
          typename ByValue<T>::type beta, T* c, Int ldc) {
    if (fake_aocl_status != 0) { return fake_aocl_status; }
    const auto view = described(*static_cast<const Matrix*>(a), *static_cast<const Descr*>(d));
    if (lacks(view) || view.format != Format::csr || view.kind == Kind::triangular) { return kNotImplemented; }
    const T al = fromC<T>(alpha);
    const T be = fromC<T>(beta);
    const T one(1);
    // beta * C is computed, also when beta is zero.
    const long long rows = opOf(op) == Op::no_trans ? view.rows : view.cols;
    for (long long i = 0; i < rows; ++i) {
        for (long long j = 0; j < n; ++j) {
            c[order == 0 ? (i * ldc) + j : i + (j * ldc)] *= be;
        }
    }
    return ok(referenceProvider().spmm(layoutOf(order), opOf(op), &al, view, nullptr, b, n, ldb, &one, c, ldc)) ? kSuccess : kInvalidValue;
}

template <class T>
int trsm(int op, typename ByValue<T>::type alpha, const void* a, const void* d, int order, const T* b, Int n, Int ldb, T* x, Int ldx) {
    if (fake_aocl_status != 0) { return fake_aocl_status; }
    const auto view = described(*static_cast<const Matrix*>(a), *static_cast<const Descr*>(d));
    if (view.format == Format::bsr) { return kNotImplemented; }
    const T al = fromC<T>(alpha);
    return ok(referenceProvider().trsm(layoutOf(order), opOf(op), &al, view, nullptr, b, n, ldb, x, ldx)) ? kSuccess : kInvalidValue;
}

/**
 * @brief A new CSR matrix from what @p run hands to the function it gets, one-based to show that the
 *        Adapter reads the base.
 */
template <class F>
int make(void** made, F&& run) {
    if (fake_aocl_status != 0) { return fake_aocl_status; }
    auto* const matrix = new Matrix{};
    const auto st = run([&](const MatrixView& csr) {
        const auto* offsets = static_cast<const std::int64_t*>(csr.offsets);
        const auto* indices = static_cast<const std::int64_t*>(csr.indices);
        for (long long i = 0; i <= csr.rows; ++i) {
            matrix->offsets.push_back(static_cast<Int>(offsets[i] + 1));
        }
        for (long long k = 0; k < csr.nnz; ++k) {
            matrix->indices.push_back(static_cast<Int>(indices[k] + 1));
        }
        const std::size_t size = withValueType(csr.dtype, []<class T>(std::type_identity<T>) { return sizeof(T); });
        const auto* bytes = static_cast<const std::byte*>(csr.values);
        matrix->own_values.assign(bytes, bytes + (static_cast<std::size_t>(csr.nnz) * size));
        matrix->view = csr;
        matrix->view.base = 1;
    });
    ++fake_aocl_live;
    *made = matrix;
    return ok(st) ? kSuccess : kInvalidValue;
}

/** @brief The matrix @p a in CSR, by op. */
inline int convert(const void* a, int op, void** made) {
    const auto& from = static_cast<const Matrix*>(a)->view;
    if (from.format == Format::bsr) { return kNotImplemented; }
    return make(made, [&](const auto& use) { return referenceProvider().toCsr(opOf(op), from, nullptr, use); });
}

/** @brief op(A) * op(B), of two CSR matrices with general descriptors, all stages at once. */
inline int sp2m(int op_a, const void* descr_a, const void* a, int op_b, const void* descr_b, const void* b, int request, void** made) {
    const auto left = described(*static_cast<const Matrix*>(a), *static_cast<const Descr*>(descr_a));
    const auto right = described(*static_cast<const Matrix*>(b), *static_cast<const Descr*>(descr_b));
    if (left.format != Format::csr || right.format != Format::csr || left.kind != Kind::general || right.kind != Kind::general) {
        return kNotImplemented;
    }
    if (request != 2) { return kInvalidValue; }
    return make(made, [&](const auto& use) {
        return referenceProvider().spgemm(opOf(op_a), {.mat = left, .handle = nullptr}, opOf(op_b), {.mat = right, .handle = nullptr}, use);
    });
}

/** @brief alpha * op(A) + B, of two CSR matrices. */
template <class T>
int add(int op, const void* a, typename ByValue<T>::type alpha, const void* b, void** made) {
    const auto& left = static_cast<const Matrix*>(a)->view;
    const auto& right = static_cast<const Matrix*>(b)->view;
    if (left.format != Format::csr || right.format != Format::csr) { return kNotImplemented; }
    const T al = fromC<T>(alpha);
    return make(made, [&](const auto& use) {
        return referenceProvider().add(opOf(op), &al, {.mat = left, .handle = nullptr}, {.mat = right, .handle = nullptr}, use);
    });
}

template <class T>
int exportCsr(void* a, int* base, Int* m, Int* n, Int* nnz, Int** offsets, Int** indices, T** values) {
    auto& matrix = *static_cast<Matrix*>(a);
    *base = matrix.view.base;
    *m = static_cast<Int>(matrix.view.rows);
    *n = static_cast<Int>(matrix.view.cols);
    *nnz = static_cast<Int>(matrix.view.nnz);
    *offsets = matrix.offsets.data();
    *indices = matrix.indices.data();
    *values = reinterpret_cast<T*>(matrix.own_values.data());
    return kSuccess;
}

inline int hint(int op, std::int64_t calls) {
    fake_aocl_hint[0] = op;
    fake_aocl_hint[1] = calls;
    return fake_aocl_status;
}

using C = std::complex<float>;
using Z = std::complex<double>;
using CStruct = ComplexStruct<float>;
using ZStruct = ComplexStruct<double>;

} // namespace fake_aocl

extern "C" {
int aoclsparse_create_scsr(void** made, int base, aoclsparse_int m, aoclsparse_int n, aoclsparse_int nnz, aoclsparse_int* offsets,
                           aoclsparse_int* indices, float* values) {
    return fake_aocl::create(made, fake_aocl::Format::csr, base, m, n, nnz, offsets, indices, values);
}
int aoclsparse_create_scsc(void** made, int base, aoclsparse_int m, aoclsparse_int n, aoclsparse_int nnz, aoclsparse_int* offsets,
                           aoclsparse_int* indices, float* values) {
    return fake_aocl::create(made, fake_aocl::Format::csc, base, m, n, nnz, offsets, indices, values);
}
int aoclsparse_smv(int op, const float* alpha, void* a, void* descr, const float* x, const float* beta, float* y) {
    return fake_aocl::mv(op, alpha, a, descr, x, beta, y);
}
int aoclsparse_scsrmm(int op, float alpha, void* a, void* descr, int order, const float* b, aoclsparse_int n, aoclsparse_int ldb,
                      float beta, float* c, aoclsparse_int ldc) {
    return fake_aocl::csrmm<float>(op, alpha, a, descr, order, b, n, ldb, beta, c, ldc);
}
int aoclsparse_strsv(int op, float alpha, void* a, void* descr, const float* b, float* x) {
    return fake_aocl::trsm<float>(op, alpha, a, descr, 0, b, 1, 1, x, 1);
}
int aoclsparse_strsm(int op, float alpha, void* a, void* descr, int order, const float* b, aoclsparse_int n, aoclsparse_int ldb, float* x,
                     aoclsparse_int ldx) {
    return fake_aocl::trsm<float>(op, alpha, a, descr, order, b, n, ldb, x, ldx);
}
int aoclsparse_export_scsr(void* a, int* base, aoclsparse_int* m, aoclsparse_int* n, aoclsparse_int* nnz, aoclsparse_int** offsets,
                           aoclsparse_int** indices, float** values) {
    return fake_aocl::exportCsr(a, base, m, n, nnz, offsets, indices, values);
}
int aoclsparse_create_sbsr(void** made, int base, int order, aoclsparse_int m, aoclsparse_int n, aoclsparse_int size,
                           aoclsparse_int* offsets, aoclsparse_int* indices, float* values, bool /*fast_check*/) {
    return fake_aocl::createBsr(made, base, order, m, n, size, offsets, indices, values);
}
int aoclsparse_sadd(int op, void* a, float alpha, void* b, void** made) { return fake_aocl::add<float>(op, a, alpha, b, made); }

int aoclsparse_create_dcsr(void** made, int base, aoclsparse_int m, aoclsparse_int n, aoclsparse_int nnz, aoclsparse_int* offsets,
                           aoclsparse_int* indices, double* values) {
    return fake_aocl::create(made, fake_aocl::Format::csr, base, m, n, nnz, offsets, indices, values);
}
int aoclsparse_create_dcsc(void** made, int base, aoclsparse_int m, aoclsparse_int n, aoclsparse_int nnz, aoclsparse_int* offsets,
                           aoclsparse_int* indices, double* values) {
    return fake_aocl::create(made, fake_aocl::Format::csc, base, m, n, nnz, offsets, indices, values);
}
int aoclsparse_dmv(int op, const double* alpha, void* a, void* descr, const double* x, const double* beta, double* y) {
    return fake_aocl::mv(op, alpha, a, descr, x, beta, y);
}
int aoclsparse_dcsrmm(int op, double alpha, void* a, void* descr, int order, const double* b, aoclsparse_int n, aoclsparse_int ldb,
                      double beta, double* c, aoclsparse_int ldc) {
    return fake_aocl::csrmm<double>(op, alpha, a, descr, order, b, n, ldb, beta, c, ldc);
}
int aoclsparse_dtrsv(int op, double alpha, void* a, void* descr, const double* b, double* x) {
    return fake_aocl::trsm<double>(op, alpha, a, descr, 0, b, 1, 1, x, 1);
}
int aoclsparse_dtrsm(int op, double alpha, void* a, void* descr, int order, const double* b, aoclsparse_int n, aoclsparse_int ldb,
                     double* x, aoclsparse_int ldx) {
    return fake_aocl::trsm<double>(op, alpha, a, descr, order, b, n, ldb, x, ldx);
}
int aoclsparse_export_dcsr(void* a, int* base, aoclsparse_int* m, aoclsparse_int* n, aoclsparse_int* nnz, aoclsparse_int** offsets,
                           aoclsparse_int** indices, double** values) {
    return fake_aocl::exportCsr(a, base, m, n, nnz, offsets, indices, values);
}
int aoclsparse_create_dbsr(void** made, int base, int order, aoclsparse_int m, aoclsparse_int n, aoclsparse_int size,
                           aoclsparse_int* offsets, aoclsparse_int* indices, double* values, bool /*fast_check*/) {
    return fake_aocl::createBsr(made, base, order, m, n, size, offsets, indices, values);
}
int aoclsparse_dadd(int op, void* a, double alpha, void* b, void** made) { return fake_aocl::add<double>(op, a, alpha, b, made); }

int aoclsparse_create_ccsr(void** made, int base, aoclsparse_int m, aoclsparse_int n, aoclsparse_int nnz, aoclsparse_int* offsets,
                           aoclsparse_int* indices, fake_aocl::C* values) {
    return fake_aocl::create(made, fake_aocl::Format::csr, base, m, n, nnz, offsets, indices, values);
}
int aoclsparse_create_ccsc(void** made, int base, aoclsparse_int m, aoclsparse_int n, aoclsparse_int nnz, aoclsparse_int* offsets,
                           aoclsparse_int* indices, fake_aocl::C* values) {
    return fake_aocl::create(made, fake_aocl::Format::csc, base, m, n, nnz, offsets, indices, values);
}
int aoclsparse_cmv(int op, const fake_aocl::C* alpha, void* a, void* descr, const fake_aocl::C* x, const fake_aocl::C* beta,
                   fake_aocl::C* y) {
    return fake_aocl::mv(op, alpha, a, descr, x, beta, y);
}
int aoclsparse_ccsrmm(int op, fake_aocl::CStruct alpha, void* a, void* descr, int order, const fake_aocl::C* b, aoclsparse_int n,
                      aoclsparse_int ldb, fake_aocl::CStruct beta, fake_aocl::C* c, aoclsparse_int ldc) {
    return fake_aocl::csrmm<fake_aocl::C>(op, alpha, a, descr, order, b, n, ldb, beta, c, ldc);
}
int aoclsparse_ctrsv(int op, fake_aocl::CStruct alpha, void* a, void* descr, const fake_aocl::C* b, fake_aocl::C* x) {
    return fake_aocl::trsm<fake_aocl::C>(op, alpha, a, descr, 0, b, 1, 1, x, 1);
}
int aoclsparse_ctrsm(int op, fake_aocl::CStruct alpha, void* a, void* descr, int order, const fake_aocl::C* b, aoclsparse_int n,
                     aoclsparse_int ldb, fake_aocl::C* x, aoclsparse_int ldx) {
    return fake_aocl::trsm<fake_aocl::C>(op, alpha, a, descr, order, b, n, ldb, x, ldx);
}
int aoclsparse_export_ccsr(void* a, int* base, aoclsparse_int* m, aoclsparse_int* n, aoclsparse_int* nnz, aoclsparse_int** offsets,
                           aoclsparse_int** indices, fake_aocl::C** values) {
    return fake_aocl::exportCsr(a, base, m, n, nnz, offsets, indices, values);
}
int aoclsparse_create_cbsr(void** made, int base, int order, aoclsparse_int m, aoclsparse_int n, aoclsparse_int size,
                           aoclsparse_int* offsets, aoclsparse_int* indices, fake_aocl::C* values, bool /*fast_check*/) {
    return fake_aocl::createBsr(made, base, order, m, n, size, offsets, indices, values);
}
int aoclsparse_cadd(int op, void* a, fake_aocl::CStruct alpha, void* b, void** made) {
    return fake_aocl::add<fake_aocl::C>(op, a, alpha, b, made);
}

int aoclsparse_create_zcsr(void** made, int base, aoclsparse_int m, aoclsparse_int n, aoclsparse_int nnz, aoclsparse_int* offsets,
                           aoclsparse_int* indices, fake_aocl::Z* values) {
    return fake_aocl::create(made, fake_aocl::Format::csr, base, m, n, nnz, offsets, indices, values);
}
int aoclsparse_create_zcsc(void** made, int base, aoclsparse_int m, aoclsparse_int n, aoclsparse_int nnz, aoclsparse_int* offsets,
                           aoclsparse_int* indices, fake_aocl::Z* values) {
    return fake_aocl::create(made, fake_aocl::Format::csc, base, m, n, nnz, offsets, indices, values);
}
int aoclsparse_zmv(int op, const fake_aocl::Z* alpha, void* a, void* descr, const fake_aocl::Z* x, const fake_aocl::Z* beta,
                   fake_aocl::Z* y) {
    return fake_aocl::mv(op, alpha, a, descr, x, beta, y);
}
int aoclsparse_zcsrmm(int op, fake_aocl::ZStruct alpha, void* a, void* descr, int order, const fake_aocl::Z* b, aoclsparse_int n,
                      aoclsparse_int ldb, fake_aocl::ZStruct beta, fake_aocl::Z* c, aoclsparse_int ldc) {
    return fake_aocl::csrmm<fake_aocl::Z>(op, alpha, a, descr, order, b, n, ldb, beta, c, ldc);
}
int aoclsparse_ztrsv(int op, fake_aocl::ZStruct alpha, void* a, void* descr, const fake_aocl::Z* b, fake_aocl::Z* x) {
    return fake_aocl::trsm<fake_aocl::Z>(op, alpha, a, descr, 0, b, 1, 1, x, 1);
}
int aoclsparse_ztrsm(int op, fake_aocl::ZStruct alpha, void* a, void* descr, int order, const fake_aocl::Z* b, aoclsparse_int n,
                     aoclsparse_int ldb, fake_aocl::Z* x, aoclsparse_int ldx) {
    return fake_aocl::trsm<fake_aocl::Z>(op, alpha, a, descr, order, b, n, ldb, x, ldx);
}
int aoclsparse_export_zcsr(void* a, int* base, aoclsparse_int* m, aoclsparse_int* n, aoclsparse_int* nnz, aoclsparse_int** offsets,
                           aoclsparse_int** indices, fake_aocl::Z** values) {
    return fake_aocl::exportCsr(a, base, m, n, nnz, offsets, indices, values);
}
int aoclsparse_create_zbsr(void** made, int base, int order, aoclsparse_int m, aoclsparse_int n, aoclsparse_int size,
                           aoclsparse_int* offsets, aoclsparse_int* indices, fake_aocl::Z* values, bool /*fast_check*/) {
    return fake_aocl::createBsr(made, base, order, m, n, size, offsets, indices, values);
}
int aoclsparse_zadd(int op, void* a, fake_aocl::ZStruct alpha, void* b, void** made) {
    return fake_aocl::add<fake_aocl::Z>(op, a, alpha, b, made);
}

int aoclsparse_destroy(void** a) {
    delete static_cast<fake_aocl::Matrix*>(*a);
    *a = nullptr;
    --fake_aocl_live;
    return 0;
}
int aoclsparse_create_mat_descr(void** descr) {
    *descr = new fake_aocl::Descr{};
    ++fake_aocl_live;
    return 0;
}
int aoclsparse_destroy_mat_descr(void* descr) {
    delete static_cast<fake_aocl::Descr*>(descr);
    --fake_aocl_live;
    return 0;
}
int aoclsparse_set_mat_index_base(void* descr, int base) {
    static_cast<fake_aocl::Descr*>(descr)->base = base;
    return 0;
}
int aoclsparse_set_mat_type(void* descr, int type) {
    static_cast<fake_aocl::Descr*>(descr)->type = type;
    return 0;
}
int aoclsparse_set_mat_fill_mode(void* descr, int fill) {
    static_cast<fake_aocl::Descr*>(descr)->fill = fill;
    return 0;
}
int aoclsparse_set_mat_diag_type(void* descr, int diag) {
    static_cast<fake_aocl::Descr*>(descr)->diag = diag;
    return 0;
}
int aoclsparse_optimize(void* /*a*/) {
    ++fake_aocl_optimizes;
    return fake_aocl_status;
}
int aoclsparse_set_mv_hint(void* /*a*/, int op, void* /*descr*/, aoclsparse_int calls) { return fake_aocl::hint(op, calls); }
int aoclsparse_set_mm_hint(void* /*a*/, int op, void* /*descr*/, aoclsparse_int calls) { return fake_aocl::hint(op, calls); }
int aoclsparse_set_sv_hint(void* /*a*/, int op, void* /*descr*/, aoclsparse_int calls) { return fake_aocl::hint(op, calls); }
int aoclsparse_set_sm_hint(void* /*a*/, int op, void* /*descr*/, int /*order*/, aoclsparse_int calls) { return fake_aocl::hint(op, calls); }
int aoclsparse_convert_csr(void* a, int op, void** made) { return fake_aocl::convert(a, op, made); }
int aoclsparse_sp2m(int op_a, void* descr_a, void* a, int op_b, void* descr_b, void* b, int request, void** made) {
    return fake_aocl::sp2m(op_a, descr_a, a, op_b, descr_b, b, request, made);
}
void omp_set_num_threads(int count) { fake_aocl_threads = count; }

} // extern "C"
// NOLINTEND(misc-use-internal-linkage,readability-identifier-naming)

#endif // BLASIUS_SPARSE_TEST_AOCL_SPARSE_PROVIDER_HPP
