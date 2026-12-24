// SPDX-License-Identifier: Apache-2.0
/**
 * @file mkl_adapter.cpp
 * @brief oneMKL inspector-executor sparse adapter (experimental).
 *
 * Runs over a library opened through the provider registry
 * (libmkl_rt.so, unless the configuration or a Swap names a path), so a
 * dense Slot that selected the same file shares one instance with it.
 * Never selected unless BLASIUS_SPARSE_PROVIDER, the configuration file or
 * a Swap names it.
 *
 * One libmkl_rt serves both index widths at once: the plain names take 32-bit
 * integers in its default interface layer, and the names ending in `_64`
 * take 64-bit ones in every layer. An MKL from before those names declines ILP64
 * matrices, which then go to the Baseline provider at creation.
 *
 * The minimal MKL ABI (enum values, matrix_descr layout) is declared
 * locally so no MKL headers are required to build.
 */
#include <algorithm>
#include <complex>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>

#include "borrowed_arrays.hpp"
#include "logging.hpp"
#include "scalar_abi.hpp"
#include "sparse_adapter.hpp"

namespace blasius::sparse {

namespace {

/**
 * @brief An MKL sparse matrix handle (`sparse_matrix_t`).
 *
 * The rest of this group is the minimal mkl_spblas.h ABI surface BLASius
 * uses, declared here so that building BLASius needs no MKL headers.
 */
using mkl_mat_t = void*;
/** @brief `struct matrix_descr`: matrix type, fill mode and diagonal type. */
struct MklMatrixDescr {
    int type;
    int mode;
    int diag;
};
constexpr int kMklStatusSuccess = 0;         // SPARSE_STATUS_SUCCESS
constexpr int kMklStatusNotSupported = 6;    // SPARSE_STATUS_NOT_SUPPORTED
constexpr int kMklOpNonTranspose = 10;       // SPARSE_OPERATION_NON_TRANSPOSE
constexpr int kMklOpTranspose = 11;          // SPARSE_OPERATION_TRANSPOSE
constexpr int kMklOpConjTranspose = 12;      // SPARSE_OPERATION_CONJUGATE_TRANSPOSE
constexpr int kMklMatrixTypeGeneral = 20;    // SPARSE_MATRIX_TYPE_GENERAL
constexpr int kMklMatrixTypeSymmetric = 21;  // SPARSE_MATRIX_TYPE_SYMMETRIC
constexpr int kMklMatrixTypeHermitian = 22;  // SPARSE_MATRIX_TYPE_HERMITIAN
constexpr int kMklMatrixTypeTriangular = 23; // SPARSE_MATRIX_TYPE_TRIANGULAR
constexpr int kMklFillModeLower = 40;        // SPARSE_FILL_MODE_LOWER
constexpr int kMklFillModeUpper = 41;        // SPARSE_FILL_MODE_UPPER
constexpr int kMklDiagNonUnit = 50;          // SPARSE_DIAG_NON_UNIT
constexpr int kMklDiagUnit = 51;             // SPARSE_DIAG_UNIT
constexpr int kMklLayoutRowMajor = 101;      // SPARSE_LAYOUT_ROW_MAJOR
constexpr int kMklLayoutColumnMajor = 102;   // SPARSE_LAYOUT_COLUMN_MAJOR
constexpr int kMklStageFullMult = 90;        // SPARSE_STAGE_FULL_MULT

/** @brief The entry points for values of type @p T, and MKL integers of type @p Index. */
template <class T, class Index>
struct TypedCalls {
    using scalar = ByValue<T>::type; /**< alpha and beta */
    using create_csr_fn = int(mkl_mat_t*, int, Index, Index, Index*, Index*, Index*, T*);
    using create_coo_fn = int(mkl_mat_t*, int, Index, Index, Index, Index*, Index*, T*);
    using create_bsr_fn = int(mkl_mat_t*, int, int, Index, Index, Index, Index*, Index*, Index*, T*);
    using export_csr_fn = int(mkl_mat_t, int*, Index*, Index*, Index**, Index**, Index**, T**);
    using export_bsr_fn = int(mkl_mat_t, int*, int*, Index*, Index*, Index*, Index**, Index**, Index**, T**);
    using add_fn = int(int, mkl_mat_t, scalar, mkl_mat_t, mkl_mat_t*);
    using mv_fn = int(int, scalar, mkl_mat_t, MklMatrixDescr, const T*, scalar, T*);
    using mm_fn = int(int, scalar, mkl_mat_t, MklMatrixDescr, int, const T*, Index, Index, scalar, T*, Index);
    using trsv_fn = int(int, scalar, mkl_mat_t, MklMatrixDescr, const T*, T*);
    using trsm_fn = int(int, scalar, mkl_mat_t, MklMatrixDescr, int, const T*, Index, Index, T*, Index);

    create_csr_fn* create_csr{nullptr}; /**< mkl_sparse_?_create_csr */
    mv_fn* mv{nullptr};                 /**< mkl_sparse_?_mv */
    mm_fn* mm{nullptr};                 /**< mkl_sparse_?_mm */
    create_csr_fn* create_csc{nullptr}; /**< mkl_sparse_?_create_csc; optional, as are the rest */
    create_coo_fn* create_coo{nullptr}; /**< mkl_sparse_?_create_coo */
    create_bsr_fn* create_bsr{nullptr}; /**< mkl_sparse_?_create_bsr */
    trsv_fn* trsv{nullptr};             /**< mkl_sparse_?_trsv */
    trsm_fn* trsm{nullptr};             /**< mkl_sparse_?_trsm */
    export_csr_fn* export_csr{nullptr}; /**< mkl_sparse_?_export_csr */
    export_bsr_fn* export_bsr{nullptr}; /**< mkl_sparse_?_export_bsr */
    add_fn* add{nullptr};               /**< mkl_sparse_?_add */

    /** @brief Whether the library has the ones the Adapter can't do without. */
    [[nodiscard]] bool complete() const { return create_csr != nullptr && mv != nullptr && mm != nullptr; }
};

/** @brief The entry points that do not depend on the datatype. */
template <class Index>
struct CommonCalls {
    using destroy_fn = int(mkl_mat_t);
    using optimize_fn = int(mkl_mat_t);
    using mv_hint_fn = int(mkl_mat_t, int, MklMatrixDescr, Index);
    using mm_hint_fn = int(mkl_mat_t, int, MklMatrixDescr, int, Index, Index);
    using convert_csr_fn = int(mkl_mat_t, int, mkl_mat_t*);
    using sp2m_fn = int(int, MklMatrixDescr, mkl_mat_t, int, MklMatrixDescr, mkl_mat_t, int, mkl_mat_t*);

    destroy_fn* destroy{nullptr};         /**< mkl_sparse_destroy */
    optimize_fn* optimize{nullptr};       /**< mkl_sparse_optimize; optional, as are the hints */
    mv_hint_fn* mv_hint{nullptr};         /**< mkl_sparse_set_mv_hint */
    mm_hint_fn* mm_hint{nullptr};         /**< mkl_sparse_set_mm_hint */
    mv_hint_fn* sv_hint{nullptr};         /**< mkl_sparse_set_sv_hint */
    mm_hint_fn* sm_hint{nullptr};         /**< mkl_sparse_set_sm_hint */
    convert_csr_fn* convert_csr{nullptr}; /**< mkl_sparse_convert_csr */
    sp2m_fn* sp2m{nullptr};               /**< mkl_sparse_sp2m */
};

/** @brief The SPARSE_OPERATION_* value of @p op. */
int mklOp(Op op) {
    switch (op) {
        case Op::trans: return kMklOpTranspose;
        case Op::conj_trans: return kMklOpConjTranspose;
        default: return kMklOpNonTranspose;
    }
}

/** @brief The SPARSE_LAYOUT_* value of @p layout. */
int mklLayout(Layout layout) { return layout == Layout::col_major ? kMklLayoutColumnMajor : kMklLayoutRowMajor; }

/** @brief What @p mat's entries stand for, as MKL takes it: with each call, not at creation. */
MklMatrixDescr mklDescr(const MatrixView& mat) {
    if (mat.kind == Kind::general) { return {.type = kMklMatrixTypeGeneral, .mode = 0, .diag = 0}; }
    const bool complex = mat.dtype == Dtype::c || mat.dtype == Dtype::z;
    int type = kMklMatrixTypeSymmetric; // and a real Hermitian matrix is symmetric
    if (mat.kind == Kind::triangular) { type = kMklMatrixTypeTriangular; }
    if (mat.kind == Kind::hermitian && complex) { type = kMklMatrixTypeHermitian; }
    return {
        .type = type,
        .mode = mat.fill == Fill::lower ? kMklFillModeLower : kMklFillModeUpper,
        .diag = mat.diag == Diag::unit ? kMklDiagUnit : kMklDiagNonUnit,
    };
}

/** @brief An operation's sparse_status_t: what MKL does not support is a Gap. */
Status fromMkl(int st) {
    switch (st) {
        case kMklStatusSuccess: return Status::Ok;
        case kMklStatusNotSupported: return Status::Unsupported;
        default: return Status::ProviderFailure;
    }
}

/**
 * @brief oneMKL inspector-executor sparse BLAS behind the Adapter interface, for matrices whose
 *        indices are @p Index: `int` over the plain names, `std::int64_t` over the `_64` ones.
 *
 * createHandle() builds an MKL matrix handle over the borrowed arrays, so
 * the operations run on MKL's own structure. For what MKL can't do with a CSC
 * handle there is a second one, of the same arrays as the transposed matrix in CSR
 * (borrowed_arrays.hpp), made when it is first needed; route() chooses. Only optimize() gives MKL hints
 * and calls mkl_sparse_optimize: a hinted, optimised handle works from a
 * private copy of the values.
 */
template <class Index>
class MklAdapter final : public Adapter {
  public:
    /** @brief nullptr when `lib` lacks the sparse entry points. */
    static std::unique_ptr<Adapter> tryCreate(providers::SharedLibrary& lib) {
        // A path= is offered to every Adapter in turn, so another vendor's library is no surprise here.
        if (lib.symbol("mkl_sparse_destroy") == nullptr) { return nullptr; }
        std::unique_ptr<MklAdapter> adapter{new MklAdapter(lib)};
        if (tooOld(lib)) {
            adapter->loaded_ = false;
            log(LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE, .slot = sparseSlot(kIlp64), .provider = "mkl"},
                "this oneMKL is older than 2024.1 and returns wrong sparse results; it declines every matrix");
            return adapter;
        }
        if (!adapter->loaded_) {
            // An MKL from before the 64-bit names is still an MKL: it responds, and declines each matrix.
            if (kIlp64 && lib.symbol("mkl_sparse_d_create_csr") != nullptr) {
                log(LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE, .slot = sparseSlot(true), .provider = "mkl"},
                    "this oneMKL has no 64-bit sparse interface (mkl_sparse_*_64); it declines ILP64 matrices");
                return adapter;
            }
            log(LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE}, "MKL sparse library loaded but symbols are missing");
            return nullptr;
        }
        return adapter;
    }

    [[nodiscard]] const char* name() const override { return "mkl"; }

    void setNumThreads(int count) override {
        if (set_threads_ != nullptr) { set_threads_(count); }
    }

    Status createHandle(const MatrixView& mat, void** handle) override {
        *handle = nullptr;
        if (!loaded_ || (mat.width == config::IndexWidth::ILP64) != kIlp64 || mat.index_width != mat.width) { return Status::Unsupported; }
        if (mat.format == Format::coo && mat.nnz == 0) { return Status::Unsupported; } // MKL refuses its null arrays
        if (mat.block_rows != mat.block_cols) { return Status::Unsupported; }          // it has square blocks only

        // MKL (2026.1) returns success and wrong results for a matrix with repeated entries: in products with a dense
        // matrix, in every solve, and once optimised with a vector too.
        if (entriesRepeat(mat)) { return Status::Unsupported; }

        auto held = std::make_unique<Held>();
        held->ascends = entriesAscend(mat);
        int st = create(mat, &held->own);
        if (st == kMklStatusNotSupported && mat.format == Format::csc) { st = create(transposedView(mat), &held->view); }
        if (st == kMklStatusNotSupported) { return Status::Unsupported; }
        if (st != kMklStatusSuccess) {
            const auto routine = symbolName(letter(mat.dtype), createName(mat.format));
            log(LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_SPARSE_DECLINED, .routine = routine}, routine, " failed with status ", st);
            return Status::ProviderFailure;
        }
        *handle = held.release();
        return Status::Ok;
    }

    void destroyHandle(void* handle) override {
        const std::unique_ptr<Held> held{static_cast<Held*>(handle)};
        if (held == nullptr) { return; }
        for (auto* m : {held->own, held->view}) {
            if (m != nullptr) { common_.destroy(m); }
        }
    }

    Status optimize(const MatrixView& mat, void* handle, const Hint& hint) override {
        if (handle == nullptr || common_.optimize == nullptr) { return Status::Ok; }
        const bool dense = hint.task == abi::sparse_task::spmm || hint.task == abi::sparse_task::trsm;
        const auto on = route(hint.task, hint.op, dense ? hint.layout : Layout::row_major, mat, handle);
        if (!on) { return Status::Ok; } // another provider's to run, so there is nothing to prepare
        const auto calls = static_cast<Index>(std::min<long long>(hint.expected_calls, std::numeric_limits<Index>::max()));
        int st = kMklStatusSuccess;
        if (!dense) {
            auto* const give = hint.task == abi::sparse_task::spmv ? common_.mv_hint : common_.sv_hint;
            if (give == nullptr) { return Status::Ok; }
            st = give(on->mat, on->op, on->descr, calls);
        } else {
            auto* const give = hint.task == abi::sparse_task::spmm ? common_.mm_hint : common_.sm_hint;
            // An operation this wide is not MKL's to run either.
            if (give == nullptr || !std::in_range<Index>(hint.ncols)) { return Status::Ok; }
            st = give(on->mat, on->op, on->descr, mklLayout(hint.layout), static_cast<Index>(hint.ncols), calls);
        }
        if (st == kMklStatusSuccess) { st = common_.optimize(on->mat); }
        // Advice MKL has no use for is not an error.
        return st == kMklStatusNotSupported ? Status::Ok : fromMkl(st);
    }

    Status spmv(Op op, const void* alpha, const MatrixView& mat, void* handle, const void* x, const void* beta, void* y) override {
        const auto on = route(abi::sparse_task::spmv, op, Layout::row_major, mat, handle);
        if (!on) { return Status::Unsupported; }
        return fromMkl(withValueType(mat.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            return typed<T>().mv(on->op, byValue<T>(alpha), on->mat, on->descr, static_cast<const T*>(x), byValue<T>(beta),
                                 static_cast<T*>(y));
        }));
    }

    Status spmm(Layout layout, Op op, const void* alpha, const MatrixView& mat, void* handle, const void* b, long long ncols_b,
                long long ldb, const void* beta, void* c, long long ldc) override {
        const auto on = route(abi::sparse_task::spmm, op, layout, mat, handle);
        if (!on || ignoresStride(mat, layout, ncols_b, ldb, ldc)) { return Status::Unsupported; }
        if (ncols_b == 0) { return Status::Ok; } // nothing to compute, which MKL calls an invalid value
        // The LP64 interface takes 32-bit sizes; leave one that would be cut short to the Baseline provider.
        if (!std::in_range<Index>(ncols_b) || !std::in_range<Index>(ldb) || !std::in_range<Index>(ldc)) { return Status::Unsupported; }
        return fromMkl(withValueType(mat.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            return typed<T>().mm(on->op, byValue<T>(alpha), on->mat, on->descr, mklLayout(layout), static_cast<const T*>(b),
                                 static_cast<Index>(ncols_b), static_cast<Index>(ldb), byValue<T>(beta), static_cast<T*>(c),
                                 static_cast<Index>(ldc));
        }));
    }

    Status trsv(Op op, const void* alpha, const MatrixView& mat, void* handle, const void* b, void* x) override {
        const auto on = route(abi::sparse_task::trsv, op, Layout::row_major, mat, handle);
        if (!on) { return Status::Unsupported; }
        return fromMkl(withValueType(mat.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            auto* const run = typed<T>().trsv;
            if (run == nullptr) { return kMklStatusNotSupported; }
            return run(on->op, byValue<T>(alpha), on->mat, on->descr, static_cast<const T*>(b), static_cast<T*>(x));
        }));
    }

    Status trsm(Layout layout, Op op, const void* alpha, const MatrixView& mat, void* handle, const void* b, long long ncols, long long ldb,
                void* x, long long ldx) override {
        const auto on = route(abi::sparse_task::trsm, op, layout, mat, handle);
        if (!on || ignoresStride(mat, layout, ncols, ldb, ldx)) { return Status::Unsupported; }
        if (ncols == 0) { return Status::Ok; }
        if (!std::in_range<Index>(ncols) || !std::in_range<Index>(ldb) || !std::in_range<Index>(ldx)) { return Status::Unsupported; }
        return fromMkl(withValueType(mat.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            auto* const run = typed<T>().trsm;
            if (run == nullptr) { return kMklStatusNotSupported; }
            return run(on->op, byValue<T>(alpha), on->mat, on->descr, mklLayout(layout), static_cast<const T*>(b),
                       static_cast<Index>(ncols), static_cast<Index>(ldb), static_cast<T*>(x), static_cast<Index>(ldx));
        }));
    }

    Status toCsr(Op op, const MatrixView& mat, void* handle, const std::function<void(const MatrixView&)>& use) override {
        if (handle == nullptr || common_.convert_csr == nullptr) { return Status::Unsupported; }
        auto* const own = static_cast<Held*>(handle)->own;
        // BSR's offsets count blocks, and those of the CSR matrix might not count its entries.
        if (own == nullptr || !std::in_range<Index>(mat.nnz * mat.block_rows * mat.block_cols)) { return Status::Unsupported; }
        mkl_mat_t made = nullptr;
        if (const int st = common_.convert_csr(own, mklOp(op), &made); st != kMklStatusSuccess) { return fromMkl(st); }
        auto csr = mat;
        csr.format = Format::csr;
        return show(made, csr, use);
    }

    Status spgemm(Op op_a, const Operand& a, Op op_b, const Operand& b, const std::function<void(const MatrixView&)>& use) override {
        if (common_.sp2m == nullptr || !multiplies(a.mat, b.mat)) { return Status::Unsupported; }
        const auto left = byRows(op_a, a);
        const auto right = byRows(op_b, b);
        if (!left || !right) { return Status::Unsupported; }
        mkl_mat_t made = nullptr;
        const int st = common_.sp2m(left->op, left->descr, left->mat, right->op, right->descr, right->mat, kMklStageFullMult, &made);
        if (st != kMklStatusSuccess) { return fromMkl(st); }
        auto product = a.mat;
        if (product.format != Format::bsr) { product.format = Format::csr; }
        return show(made, product, use);
    }

    Status add(Op op, const void* alpha, const Operand& a, const Operand& b, const std::function<void(const MatrixView&)>& use) override {
        if (!multiplies(a.mat, b.mat)) { return Status::Unsupported; }
        const auto on = sumOverRows(op, a.mat, b.mat);
        auto* const left = rowsHandle(a.mat, a.handle);
        auto* const right = rowsHandle(b.mat, b.handle);
        if (!on || left == nullptr || right == nullptr) { return Status::Unsupported; }
        mkl_mat_t made = nullptr;
        const int st = withValueType(a.mat.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            auto* const run = typed<T>().add;
            return run == nullptr ? kMklStatusNotSupported : run(mklOp(on->op), left, byValue<T>(alpha), right, &made);
        });
        if (st != kMklStatusSuccess) { return fromMkl(st); }
        return show(made, b.mat, use); // where B is stored by columns, the sum is too
    }

  private:
    /** @brief Whether this Adapter serves ILP64 matrices. */
    static constexpr bool kIlp64 = std::is_same_v<Index, std::int64_t>;

    /** @brief What the Adapter keeps for a matrix. */
    struct Held {
        mkl_mat_t own{nullptr};  /**< the matrix as it is; null for CSC in an MKL that can't create one */
        mkl_mat_t view{nullptr}; /**< CSC: transposedView() of it, once an operation needs that */
        bool ascends{false};     /**< entriesAscend() */
    };

    /** @brief How to ask MKL for an operation. */
    struct Route {
        mkl_mat_t mat;
        MklMatrixDescr descr;
        int op; /**< SPARSE_OPERATION_* */
    };

    /**
     * @brief The handle and the operation that give @p op on @p mat, or nothing for a Gap.
     *
     * Besides what MKL says it does not support, this keeps away from what it (2026.1) gets wrong
     * and reports as a success:
     * - a solve, unless the entries are in order;
     * - the conjugate transpose of a triangular CSC matrix times a vector, also a real one;
     * - one-based COO times a dense matrix, which with beta == 0 may read the old output;
     * - the conjugate transpose of a triangular BSR matrix with a dense matrix, which it says it does not
     *   support after it has changed the output, and in a solve with a vector, wrong before 2026.
     *
     * Those that depend on the sizes are in ignoresStride().
     *
     * @param layout How the dense matrices are stored; any for a vector.
     */
    std::optional<Route> route(abi::sparse_task task, Op op, Layout layout, const MatrixView& mat, void* handle) {
        if (handle == nullptr) { return std::nullopt; }
        auto& held = *static_cast<Held*>(handle);
        const bool vector = task == abi::sparse_task::spmv || task == abi::sparse_task::trsv;
        const bool solve = task == abi::sparse_task::trsv || task == abi::sparse_task::trsm;
        if (solve && !held.ascends) { return std::nullopt; }
        const bool real = mat.dtype == Dtype::s || mat.dtype == Dtype::d;
        if (real && op == Op::conj_trans) { op = Op::trans; }

        const auto own_works = [&] {
            if (held.own == nullptr) { return false; }
            if (mat.format == Format::csr) { return true; }
            // Which layouts MKL has not implemented for BSR depends on much; it says so itself.
            if (mat.format == Format::bsr) { return (vector && !solve) || mat.kind != Kind::triangular || op != Op::conj_trans; }
            const bool csc = mat.format == Format::csc;
            if (vector) { return solve || !csc || mat.kind != Kind::triangular || op != Op::conj_trans; }
            // MKL takes the dense matrices of CSC and COO by rows with zero-based indices and by columns with one-based ones.
            if ((layout == Layout::row_major) != (mat.base == 0)) { return false; }
            return csc || solve || mat.base == 0;
        };
        if (own_works()) { return Route{.mat = held.own, .descr = mklDescr(mat), .op = mklOp(op)}; }

        if (mat.format != Format::csc) { return std::nullopt; }
        const auto on_view = transposedOp(mat, op);
        if (!on_view) { return std::nullopt; }
        auto* const view = rowsHandle(mat, handle);
        if (view == nullptr) { return std::nullopt; }
        return Route{.mat = view, .descr = mklDescr(transposedView(mat)), .op = mklOp(*on_view)};
    }

    /**
     * @brief Whether MKL (2026.1) would take the rows of dense matrices with one column to be next to each
     *        other, whatever their leading dimensions say, as it does with BSR.
     */
    static bool ignoresStride(const MatrixView& mat, Layout layout, long long ncols, long long ld_in, long long ld_out) {
        return mat.format == Format::bsr && layout == Layout::row_major && ncols == 1 && (ld_in != 1 || ld_out != 1);
    }

    /** @brief MKL's handle for the rows of @p mat, or for CSC of its transposedView(); null where there is none. */
    mkl_mat_t rowsHandle(const MatrixView& mat, void* handle) {
        if (handle == nullptr || mat.format == Format::coo) { return nullptr; }
        auto& held = *static_cast<Held*>(handle);
        if (mat.format != Format::csc) { return held.own; }
        if (held.view == nullptr && create(transposedView(mat), &held.view) != kMklStatusSuccess) { return nullptr; }
        return held.view;
    }

    /**
     * @brief Whether MKL can multiply and add these two: general matrices with entries, both of the same
     *        blocks or both without. It refuses a matrix without entries as an invalid value.
     */
    static bool multiplies(const MatrixView& a, const MatrixView& b) {
        if (a.kind != Kind::general || b.kind != Kind::general || a.nnz == 0 || b.nnz == 0) { return false; }
        if (a.format != Format::bsr && b.format != Format::bsr) { return true; }
        return a.format == b.format && a.block_rows == b.block_rows && a.block_layout == b.block_layout;
    }

    /** @brief How to ask for @p op on a general matrix as an operand of a product, or nothing for a Gap. */
    std::optional<Route> byRows(Op op, const Operand& of) {
        const auto on = of.mat.format == Format::csc ? transposedOp(of.mat, op) : op;
        auto* const rows = rowsHandle(of.mat, of.handle);
        if (!on || rows == nullptr) { return std::nullopt; }
        return Route{.mat = rows, .descr = mklDescr(of.mat), .op = mklOp(*on)};
    }

    /**
     * @brief Hand the arrays of @p made, which MKL made and this frees, to @p use.
     * @param made MKL's matrix, in BSR when @p as is, else in CSR.
     * @param as   What it is to be seen as: with format CSC, its rows are the columns.
     * @param use  Receives the view.
     * @return Whether MKL showed them.
     */
    Status show(mkl_mat_t made, MatrixView as, const std::function<void(const MatrixView&)>& use) {
        const std::unique_ptr<void, int (*)(mkl_mat_t)> owned{made, common_.destroy};
        return withValueType(as.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            const bool blocks = as.format == Format::bsr;
            const auto& calls = typed<T>();
            if (blocks ? calls.export_bsr == nullptr : calls.export_csr == nullptr) { return Status::Unsupported; }
            int layout = 0;
            Index rows = 0;
            Index cols = 0;
            Index size = 1;
            Index* starts = nullptr;
            Index* ends = nullptr;
            Index* indices = nullptr;
            T* values = nullptr;
            const int st = blocks ? calls.export_bsr(made, &as.base, &layout, &rows, &cols, &size, &starts, &ends, &indices, &values)
                                  : calls.export_csr(made, &as.base, &rows, &cols, &starts, &ends, &indices, &values);
            if (st != kMklStatusSuccess) { return fromMkl(st); }
            if (ends != starts + 1) { return Status::Unsupported; } // rows with gaps between them, which MKL doesn't make itself
            as.rows = static_cast<long long>(rows) * size;
            as.cols = static_cast<long long>(cols) * size;
            if (as.format == Format::csc) { std::swap(as.rows, as.cols); }
            as.block_rows = as.block_cols = static_cast<int>(size);
            if (blocks) { as.block_layout = layout == kMklLayoutColumnMajor ? Layout::col_major : Layout::row_major; }
            as.nnz = starts[rows] - as.base;
            as.offsets = starts;
            as.indices = indices;
            as.values = values;
            use(as);
            return Status::Ok;
        });
    }

    /** @brief Make an MKL handle over @p mat's arrays. @return MKL's status; SPARSE_STATUS_NOT_SUPPORTED without the entry point. */
    int create(const MatrixView& mat, mkl_mat_t* made) {
        // MKL's API takes non-const pointers but does not modify the arrays in any call the Adapter makes.
        auto* offsets = const_cast<Index*>(static_cast<const Index*>(mat.offsets));
        auto* indices = const_cast<Index*>(static_cast<const Index*>(mat.indices));
        const auto rows = static_cast<Index>(mat.rows); // an LP64 matrix has int sizes, so these fit
        const auto cols = static_cast<Index>(mat.cols);
        return withValueType(mat.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            auto* values = const_cast<T*>(static_cast<const T*>(mat.values));
            const auto& calls = typed<T>();
            if (mat.format == Format::coo) {
                if (calls.create_coo == nullptr) { return kMklStatusNotSupported; }
                return calls.create_coo(made, mat.base, rows, cols, static_cast<Index>(mat.nnz), offsets, indices, values);
            }
            if (mat.format == Format::bsr) {
                if (calls.create_bsr == nullptr) { return kMklStatusNotSupported; }
                const auto size = static_cast<Index>(mat.block_rows);
                return calls.create_bsr(made, mat.base, mklLayout(mat.block_layout), rows / size, cols / size, size, offsets, offsets + 1,
                                        indices, values);
            }
            auto* const call = mat.format == Format::csc ? calls.create_csc : calls.create_csr;
            if (call == nullptr) { return kMklStatusNotSupported; }
            return call(made, mat.base, rows, cols, offsets, offsets + 1, indices, values);
        });
    }

    /**
     * @brief Whether @p lib says it is a oneMKL from before 2024.1.
     *
     * Those return success and wrong results: 2023.2 and 2024.0 for a solve with a dense right-hand side whose
     * leading dimension differs from the solution's, and 2023.2 for some products too.
     */
    static bool tooOld(providers::SharedLibrary& lib) {
        struct Version { // MKLVersion
            int major;
            int minor;
            int update; // the 1 of 2024.1
            const char* status;
            const char* build;
            const char* processor;
            const char* platform;
        };
        auto* const ask = reinterpret_cast<void (*)(Version*)>(lib.symbol("MKL_Get_Version"));
        if (ask == nullptr) { return false; }
        Version v{};
        ask(&v);
        return std::pair{v.major, v.update} < std::pair{2024, 1};
    }

    /** @brief Look up the entry points in @p lib; loaded_ says whether every required one is there. */
    explicit MklAdapter(providers::SharedLibrary& lib) {
        const auto find = [&lib]<class Fn>(Fn*& fn, const std::string& name) { fn = reinterpret_cast<Fn*>(lib.symbol(name.c_str())); };
        loaded_ = true;
        for (const auto dtype : {Dtype::s, Dtype::d, Dtype::c, Dtype::z}) {
            withValueType(dtype, [&]<class T>(std::type_identity<T> /*type*/) {
                auto& calls = typed<T>();
                find(calls.create_csr, symbolName(letter(dtype), createName(Format::csr)));
                find(calls.mv, symbolName(letter(dtype), "mv"));
                find(calls.mm, symbolName(letter(dtype), "mm"));
                find(calls.create_csc, symbolName(letter(dtype), createName(Format::csc)));
                find(calls.create_coo, symbolName(letter(dtype), createName(Format::coo)));
                find(calls.create_bsr, symbolName(letter(dtype), createName(Format::bsr)));
                find(calls.trsv, symbolName(letter(dtype), "trsv"));
                find(calls.trsm, symbolName(letter(dtype), "trsm"));
                find(calls.export_csr, symbolName(letter(dtype), "export_csr"));
                find(calls.export_bsr, symbolName(letter(dtype), "export_bsr"));
                find(calls.add, symbolName(letter(dtype), "add"));
                loaded_ = loaded_ && calls.complete();
            });
        }
        find(common_.destroy, symbolName("", "destroy"));
        find(common_.optimize, symbolName("", "optimize"));
        find(common_.mv_hint, symbolName("", "set_mv_hint"));
        find(common_.mm_hint, symbolName("", "set_mm_hint"));
        find(common_.sv_hint, symbolName("", "set_sv_hint"));
        find(common_.sm_hint, symbolName("", "set_sm_hint"));
        find(common_.convert_csr, symbolName("", "convert_csr"));
        find(common_.sp2m, symbolName("", "sp2m"));
        find(set_threads_, "MKL_Set_Num_Threads");
        loaded_ = loaded_ && common_.destroy != nullptr;
    }

    /** @brief @p dtype as MKL's names spell it, with the underscore after it. */
    static const char* letter(Dtype dtype) {
        switch (dtype) {
            case Dtype::s: return "s_";
            case Dtype::c: return "c_";
            case Dtype::z: return "z_";
            default: return "d_";
        }
    }

    /** @brief The call that makes a handle over arrays of @p format. */
    static const char* createName(Format format) {
        switch (format) {
            case Format::csc: return "create_csc";
            case Format::coo: return "create_coo";
            case Format::bsr: return "create_bsr";
            default: return "create_csr";
        }
    }

    /** @brief The name of an entry point at this width: `mkl_sparse_`, the datatype, @p call, and `_64` for ILP64. */
    static std::string symbolName(const char* datatype, const char* call) {
        return std::string{"mkl_sparse_"} + datatype + call + (kIlp64 ? "_64" : "");
    }

    /** @brief The entry points for values of type @p T. */
    template <class T>
    TypedCalls<T, Index>& typed() {
        return std::get<TypedCalls<T, Index>>(typed_);
    }

    bool loaded_{false};
    std::tuple<TypedCalls<float, Index>, TypedCalls<double, Index>, TypedCalls<std::complex<float>, Index>,
               TypedCalls<std::complex<double>, Index>>
        typed_{};
    CommonCalls<Index> common_{};
    void (*set_threads_)(int){nullptr}; /**< MKL_Set_Num_Threads: process-wide, so no per-thread re-apply */
};

} // namespace

std::unique_ptr<Adapter> makeMklAdapter(providers::SharedLibrary& lib, config::IndexWidth width) {
    return width == config::IndexWidth::ILP64 ? MklAdapter<std::int64_t>::tryCreate(lib) : MklAdapter<int>::tryCreate(lib);
}

} // namespace blasius::sparse
