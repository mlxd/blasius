// SPDX-License-Identifier: Apache-2.0
/**
 * @file aocl_adapter.cpp
 * @brief AOCL-Sparse adapter (experimental).
 *
 * Runs over a library opened through the provider registry (libaoclsparse.so, unless the
 * configuration or a Swap names a path). Never selected unless BLASIUS_SPARSE_PROVIDER, the
 * configuration file or a Swap names it.
 *
 * An AOCL-Sparse library has one index width, and the names in both builds are the same, so the
 * Adapter finds out which it has by asking it (libraryWidth()). It declines the matrices of the
 * other width, which then go to the Baseline provider at creation.
 *
 * The minimal ABI (enum values) is declared locally so no AOCL headers are required to build.
 */
#include <algorithm>
#include <array>
#include <atomic>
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
#include "compiler.hpp"
#include "logging.hpp"
#include "scalar_abi.hpp"
#include "sparse_adapter.hpp"

namespace blasius::sparse {

namespace {

using aocl_mat_t = void*;   /**< `aoclsparse_matrix` */
using aocl_descr_t = void*; /**< `aoclsparse_mat_descr` */

constexpr int kStatusSuccess = 0;        // aoclsparse_status_success
constexpr int kStatusNotImplemented = 1; // aoclsparse_status_not_implemented
constexpr int kOpNone = 111;             // aoclsparse_operation_none
constexpr int kOpTranspose = 112;        // aoclsparse_operation_transpose
constexpr int kOpConjTranspose = 113;    // aoclsparse_operation_conjugate_transpose
constexpr int kTypeGeneral = 0;          // aoclsparse_matrix_type_general
constexpr int kTypeSymmetric = 1;        // aoclsparse_matrix_type_symmetric
constexpr int kTypeHermitian = 2;        // aoclsparse_matrix_type_hermitian
constexpr int kTypeTriangular = 3;       // aoclsparse_matrix_type_triangular
constexpr int kFillLower = 0;            // aoclsparse_fill_mode_lower
constexpr int kFillUpper = 1;            // aoclsparse_fill_mode_upper
constexpr int kDiagNonUnit = 0;          // aoclsparse_diag_type_non_unit
constexpr int kDiagUnit = 1;             // aoclsparse_diag_type_unit
constexpr int kOrderRow = 0;             // aoclsparse_order_row
constexpr int kOrderColumn = 1;          // aoclsparse_order_column
constexpr int kStageFull = 2;            // aoclsparse_stage_full_computation

/** @brief The entry points for values of type @p T, and an `aoclsparse_int` of type @p Index. */
template <class T, class Index>
struct TypedCalls {
    using scalar = ByValue<T>::type; /**< alpha and beta, except in mv */
    using create_fn = int(aocl_mat_t*, int, Index, Index, Index, Index*, Index*, T*);
    using create_bsr_fn = int(aocl_mat_t*, int, int, Index, Index, Index, Index*, Index*, T*, bool);
    using mv_fn = int(int, const T*, aocl_mat_t, aocl_descr_t, const T*, const T*, T*);
    using mm_fn = int(int, scalar, aocl_mat_t, aocl_descr_t, int, const T*, Index, Index, scalar, T*, Index);
    using trsv_fn = int(int, scalar, aocl_mat_t, aocl_descr_t, const T*, T*);
    using trsm_fn = int(int, scalar, aocl_mat_t, aocl_descr_t, int, const T*, Index, Index, T*, Index);
    using export_fn = int(aocl_mat_t, int*, Index*, Index*, Index*, Index**, Index**, T**);
    using add_fn = int(int, aocl_mat_t, scalar, aocl_mat_t, aocl_mat_t*);

    create_fn* create_csr{nullptr};     /**< aoclsparse_create_?csr */
    create_fn* create_csc{nullptr};     /**< aoclsparse_create_?csc */
    mv_fn* mv{nullptr};                 /**< aoclsparse_?mv */
    mm_fn* mm{nullptr};                 /**< aoclsparse_?csrmm */
    trsv_fn* trsv{nullptr};             /**< aoclsparse_?trsv */
    trsm_fn* trsm{nullptr};             /**< aoclsparse_?trsm */
    export_fn* export_csr{nullptr};     /**< aoclsparse_export_?csr; optional, as are the rest */
    create_bsr_fn* create_bsr{nullptr}; /**< aoclsparse_create_?bsr */
    add_fn* add{nullptr};               /**< aoclsparse_?add */

    /** @brief Whether the library has the ones the Adapter can't do without. */
    [[nodiscard]] bool complete() const {
        return create_csr != nullptr && create_csc != nullptr && mv != nullptr && mm != nullptr && trsv != nullptr && trsm != nullptr;
    }
};

/** @brief The entry points that do not depend on the datatype. */
template <class Index>
struct CommonCalls {
    using destroy_fn = int(aocl_mat_t*);
    using optimize_fn = int(aocl_mat_t);
    using create_descr_fn = int(aocl_descr_t*);
    using destroy_descr_fn = int(aocl_descr_t);
    using set_descr_fn = int(aocl_descr_t, int);
    using hint_fn = int(aocl_mat_t, int, aocl_descr_t, Index);
    using sm_hint_fn = int(aocl_mat_t, int, aocl_descr_t, int, Index);
    using convert_fn = int(aocl_mat_t, int, aocl_mat_t*);
    using sp2m_fn = int(int, aocl_descr_t, aocl_mat_t, int, aocl_descr_t, aocl_mat_t, int, aocl_mat_t*);

    destroy_fn* destroy{nullptr};             /**< aoclsparse_destroy */
    create_descr_fn* create_descr{nullptr};   /**< aoclsparse_create_mat_descr */
    destroy_descr_fn* destroy_descr{nullptr}; /**< aoclsparse_destroy_mat_descr */
    set_descr_fn* set_base{nullptr};          /**< aoclsparse_set_mat_index_base */
    set_descr_fn* set_type{nullptr};          /**< aoclsparse_set_mat_type */
    set_descr_fn* set_fill{nullptr};          /**< aoclsparse_set_mat_fill_mode */
    set_descr_fn* set_diag{nullptr};          /**< aoclsparse_set_mat_diag_type */
    optimize_fn* optimize{nullptr};           /**< aoclsparse_optimize; optional, as are the rest */
    hint_fn* mv_hint{nullptr};                /**< aoclsparse_set_mv_hint */
    hint_fn* mm_hint{nullptr};                /**< aoclsparse_set_mm_hint */
    hint_fn* sv_hint{nullptr};                /**< aoclsparse_set_sv_hint */
    sm_hint_fn* sm_hint{nullptr};             /**< aoclsparse_set_sm_hint */
    convert_fn* convert_csr{nullptr};         /**< aoclsparse_convert_csr */
    sp2m_fn* sp2m{nullptr};                   /**< aoclsparse_sp2m */

    /** @brief Whether the library has the ones the Adapter can't do without. */
    [[nodiscard]] bool complete() const {
        return destroy != nullptr && create_descr != nullptr && destroy_descr != nullptr && set_base != nullptr && set_type != nullptr &&
            set_fill != nullptr && set_diag != nullptr;
    }
};

/** @brief The aoclsparse_operation value of @p op. */
int aoclOp(Op op) {
    switch (op) {
        case Op::trans: return kOpTranspose;
        case Op::conj_trans: return kOpConjTranspose;
        default: return kOpNone;
    }
}

/** @brief The aoclsparse_order value of @p layout. */
int aoclOrder(Layout layout) { return layout == Layout::col_major ? kOrderColumn : kOrderRow; }

/** @brief The aoclsparse_matrix_type value of @p mat. */
int aoclType(const MatrixView& mat) {
    switch (mat.kind) {
        case Kind::symmetric: return kTypeSymmetric;
        case Kind::hermitian: return mat.dtype == Dtype::c || mat.dtype == Dtype::z ? kTypeHermitian : kTypeSymmetric;
        case Kind::triangular: return kTypeTriangular;
        default: return kTypeGeneral;
    }
}

/** @brief An operation's aoclsparse_status: what AOCL-Sparse has not implemented is a Gap. */
Status fromAocl(int st) {
    switch (st) {
        case kStatusSuccess: return Status::Ok;
        case kStatusNotImplemented: return Status::Unsupported;
        default: return Status::ProviderFailure;
    }
}

/** @brief `aoclsparse_create_dcsr` as libraryWidth() calls it, whichever width it has. */
using probe_fn = int(aocl_mat_t*, int, std::int64_t, std::int64_t, std::int64_t, const void*, void*, double*);

/** @brief Call @p create for a 1x1 matrix without entries; a function of its own for the attribute. */
BLASIUS_NO_SANITIZE_FUNCTION int createEmpty(probe_fn* create, aocl_mat_t* made, const void* offsets) {
    std::int64_t index = 0;
    double value = 0.0;
    return create(made, 0, 1, 1, 0, offsets, &index, &value);
}

/**
 * @brief The index width of an AOCL-Sparse library, or nothing when it does not respond like one.
 *
 * No entry point tells, so this creates a 1x1 matrix without entries from offsets that are valid
 * (0, 0) when read as 32-bit integers and not when read as 64-bit ones. The sizes are passed as
 * 64-bit integers, which a callee that takes 32-bit ones reads right on every platform AOCL has.
 */
std::optional<config::IndexWidth> libraryWidth(providers::SharedLibrary& lib) {
    using destroy_fn = int(aocl_mat_t*);
    auto* const create = reinterpret_cast<probe_fn*>(lib.symbol("aoclsparse_create_dcsr"));
    auto* const destroy = reinterpret_cast<destroy_fn*>(lib.symbol("aoclsparse_destroy"));
    if (create == nullptr || destroy == nullptr) { return std::nullopt; }
    const auto accepts = [&](const void* offsets) {
        aocl_mat_t m = nullptr;
        if (createEmpty(create, &m, offsets) != kStatusSuccess) { return false; }
        (void)destroy(&m);
        return true;
    };
    constexpr int kInvalid = std::numeric_limits<int>::max();
    alignas(std::int64_t) constexpr std::array<int, 4> narrow{0, 0, kInvalid, kInvalid};
    constexpr std::array<std::int64_t, 2> wide{0, 0};
    if (accepts(narrow.data())) { return config::IndexWidth::LP64; }
    if (accepts(wide.data())) { return config::IndexWidth::ILP64; }
    return std::nullopt;
}

/**
 * @brief AOCL-Sparse behind the Adapter interface, for matrices whose indices are @p Index.
 *
 * createHandle() builds an AOCL-Sparse matrix over the borrowed arrays. The library may make a
 * private copy at the first operation, hinted or not, and its own way to pass new values writes them
 * into the caller's array. So changed values mean a new handle, which is what
 * Adapter::valuesChanged() does.
 */
template <class Index>
class AoclAdapter final : public Adapter {
  public:
    /** @brief nullptr when `lib` lacks the sparse entry points. */
    static std::unique_ptr<Adapter> tryCreate(providers::SharedLibrary& lib) {
        // A path= is offered to every Adapter in turn, so another vendor's library is no surprise here.
        if (lib.symbol("aoclsparse_destroy") == nullptr) { return nullptr; }
        const auto width = libraryWidth(lib);
        std::unique_ptr<AoclAdapter> adapter{new AoclAdapter(lib)};
        if (!width || !adapter->loaded_) {
            log(LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE},
                "AOCL-Sparse library loaded but symbols are missing or do not respond");
            return nullptr;
        }
        adapter->loaded_ = (*width == config::IndexWidth::ILP64) == kIlp64;
        if (!adapter->loaded_) {
            // It is AOCL-Sparse all the same: it responds, and declines each matrix.
            log(LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE, .slot = sparseSlot(kIlp64), .provider = "aocl"},
                "this AOCL-Sparse library is the ", kIlp64 ? "LP64" : "ILP64", " build; it declines ", kIlp64 ? "ILP64" : "LP64",
                " matrices");
        }
        return adapter;
    }

    [[nodiscard]] const char* name() const override { return "aocl"; }

    void setNumThreads(int count) override { threads_.store(count, std::memory_order_relaxed); }

    Status createHandle(const MatrixView& mat, void** handle) override {
        *handle = nullptr;
        if (!loaded_ || (mat.width == config::IndexWidth::ILP64) != kIlp64 || mat.index_width != mat.width) { return Status::Unsupported; }
        // AOCL-Sparse can only convert a COO matrix, and refuses the null arrays of an empty one.
        if (mat.format == Format::coo || mat.nnz == 0) { return Status::Unsupported; }
        // Of BSR it (5.3) multiplies only this with a vector.
        if (mat.format == Format::bsr &&
            (mat.kind != Kind::general || mat.block_rows != mat.block_cols || mat.block_layout != Layout::col_major)) {
            return Status::Unsupported;
        }
        if (entriesRepeat(mat)) { return Status::Unsupported; } // refused on the diagonal, and elsewhere all but one may be dropped

        auto held = std::make_unique<Held>();
        if (const int st = create(mat, held->own); st != kStatusSuccess) {
            drop(*held);
            log(LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_SPARSE_DECLINED, .provider = "aocl"},
                "AOCL-Sparse failed to create a matrix, with status ", st);
            return fromAocl(st);
        }
        *handle = held.release();
        return Status::Ok;
    }

    void destroyHandle(void* handle) override {
        const std::unique_ptr<Held> held{static_cast<Held*>(handle)};
        if (held != nullptr) { drop(*held); }
    }

    Status optimize(const MatrixView& mat, void* handle, const Hint& hint) override {
        if (common_.optimize == nullptr) { return Status::Ok; }
        const auto on = route(hint.task, hint.op, mat, handle);
        if (!on) { return Status::Ok; } // another provider's to run, so there is nothing to prepare
        const auto calls = static_cast<Index>(std::min<long long>(hint.expected_calls, std::numeric_limits<Index>::max()));
        int st = kStatusNotImplemented;
        if (hint.task == abi::sparse_task::trsm) {
            if (common_.sm_hint != nullptr) { st = common_.sm_hint(on->matrix, on->op, on->descr, aoclOrder(hint.layout), calls); }
        } else {
            auto* give = common_.sv_hint;
            if (hint.task == abi::sparse_task::spmv) { give = common_.mv_hint; }
            if (hint.task == abi::sparse_task::spmm) { give = common_.mm_hint; }
            if (give != nullptr) { st = give(on->matrix, on->op, on->descr, calls); }
        }
        applyThreads();
        if (st == kStatusSuccess) { st = common_.optimize(on->matrix); }
        // Advice the library has no use for is not an error.
        return st == kStatusNotImplemented ? Status::Ok : fromAocl(st);
    }

    Status spmv(Op op, const void* alpha, const MatrixView& mat, void* handle, const void* x, const void* beta, void* y) override {
        const auto on = route(abi::sparse_task::spmv, op, mat, handle);
        if (!on) { return Status::Unsupported; }
        applyThreads();
        return fromAocl(withValueType(mat.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            return typed<T>().mv(on->op, static_cast<const T*>(alpha), on->matrix, on->descr, static_cast<const T*>(x),
                                 static_cast<const T*>(beta), static_cast<T*>(y));
        }));
    }

    Status spmm(Layout layout, Op op, const void* alpha, const MatrixView& mat, void* handle, const void* b, long long ncols_b,
                long long ldb, const void* beta, void* c, long long ldc) override {
        const auto on = route(abi::sparse_task::spmm, op, mat, handle);
        if (!on || !std::in_range<Index>(ncols_b) || !std::in_range<Index>(ldb) || !std::in_range<Index>(ldc)) {
            return Status::Unsupported;
        }
        if (ncols_b == 0) { return Status::Ok; }
        applyThreads();
        return fromAocl(withValueType(mat.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            // With beta == 0 AOCL-Sparse (5.3) still reads C, where a NaN stays one.
            if (*static_cast<const T*>(beta) == T{}) {
                const bool by_rows = layout == Layout::row_major;
                const long long rows_c = op == Op::no_trans ? mat.rows : mat.cols;
                for (long long line = 0; line < (by_rows ? rows_c : ncols_b); ++line) {
                    std::fill_n(static_cast<T*>(c) + (line * ldc), by_rows ? ncols_b : rows_c, T{});
                }
            }
            return typed<T>().mm(on->op, byValue<T>(alpha), on->matrix, on->descr, aoclOrder(layout), static_cast<const T*>(b),
                                 static_cast<Index>(ncols_b), static_cast<Index>(ldb), byValue<T>(beta), static_cast<T*>(c),
                                 static_cast<Index>(ldc));
        }));
    }

    Status trsv(Op op, const void* alpha, const MatrixView& mat, void* handle, const void* b, void* x) override {
        const auto on = route(abi::sparse_task::trsv, op, mat, handle);
        if (!on) { return Status::Unsupported; }
        applyThreads();
        return fromAocl(withValueType(mat.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            return typed<T>().trsv(on->op, byValue<T>(alpha), on->matrix, on->descr, static_cast<const T*>(b), static_cast<T*>(x));
        }));
    }

    Status trsm(Layout layout, Op op, const void* alpha, const MatrixView& mat, void* handle, const void* b, long long ncols, long long ldb,
                void* x, long long ldx) override {
        const auto on = route(abi::sparse_task::trsm, op, mat, handle);
        if (!on || !std::in_range<Index>(ncols) || !std::in_range<Index>(ldb) || !std::in_range<Index>(ldx)) { return Status::Unsupported; }
        if (ncols == 0) { return Status::Ok; }
        applyThreads();
        return fromAocl(withValueType(mat.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            return typed<T>().trsm(on->op, byValue<T>(alpha), on->matrix, on->descr, aoclOrder(layout), static_cast<const T*>(b),
                                   static_cast<Index>(ncols), static_cast<Index>(ldb), static_cast<T*>(x), static_cast<Index>(ldx));
        }));
    }

    Status toCsr(Op op, const MatrixView& mat, void* handle, const std::function<void(const MatrixView&)>& use) override {
        if (handle == nullptr || common_.convert_csr == nullptr) { return Status::Unsupported; }
        applyThreads();
        Native made;
        if (const int st = common_.convert_csr(static_cast<Held*>(handle)->own.matrix, aoclOp(op), &made.matrix); st != kStatusSuccess) {
            return fromAocl(st);
        }
        auto csr = mat;
        csr.format = Format::csr;
        return show(made, csr, use);
    }

    Status spgemm(Op op_a, const Operand& a, Op op_b, const Operand& b, const std::function<void(const MatrixView&)>& use) override {
        const auto on_a = a.mat.format == Format::csc ? transposedOp(a.mat, op_a) : op_a;
        const auto on_b = b.mat.format == Format::csc ? transposedOp(b.mat, op_b) : op_b;
        const auto* const left = generalRows(a);
        const auto* const right = generalRows(b);
        if (common_.sp2m == nullptr || !on_a || !on_b || left == nullptr || right == nullptr) { return Status::Unsupported; }
        applyThreads();
        Native made;
        const int st =
            common_.sp2m(aoclOp(*on_a), left->descr, left->matrix, aoclOp(*on_b), right->descr, right->matrix, kStageFull, &made.matrix);
        if (st != kStatusSuccess) { return fromAocl(st); }
        auto product = a.mat;
        product.format = Format::csr;
        return show(made, product, use);
    }

    Status add(Op op, const void* alpha, const Operand& a, const Operand& b, const std::function<void(const MatrixView&)>& use) override {
        const auto on = sumOverRows(op, a.mat, b.mat);
        const auto* const left = generalRows(a);
        const auto* const right = generalRows(b);
        if (!on || left == nullptr || right == nullptr) { return Status::Unsupported; }
        applyThreads();
        Native made;
        const int st = withValueType(a.mat.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            auto* const run = typed<T>().add;
            return run == nullptr ? kStatusNotImplemented
                                  : run(aoclOp(on->op), left->matrix, byValue<T>(alpha), right->matrix, &made.matrix);
        });
        if (st != kStatusSuccess) { return fromAocl(st); }
        return show(made, b.mat, use); // where B is stored by columns, the sum is too
    }

  private:
    /** @brief Whether this Adapter serves ILP64 matrices. */
    static constexpr bool kIlp64 = std::is_same_v<Index, std::int64_t>;

    /** @brief A matrix as AOCL-Sparse holds it. */
    struct Native {
        aocl_mat_t matrix{nullptr};
        aocl_descr_t descr{nullptr};
    };

    /** @brief What the Adapter keeps for a matrix. */
    struct Held {
        Native own;  /**< the matrix as it is */
        Native view; /**< CSC: transposedView() of it, once an operation needs that */
    };

    /** @brief How to ask AOCL-Sparse for an operation. */
    struct Route {
        aocl_mat_t matrix;
        aocl_descr_t descr;
        int op; /**< aoclsparse_operation */
    };

    /**
     * @brief The matrix and the operation that give @p op on @p mat, or nothing for a Gap.
     *
     * AOCL-Sparse multiplies a dense matrix with CSR only, so CSC goes there as its transposedView().
     * What it says it has not implemented is not repeated here, but what it (5.3) gets wrong and
     * reports as a success is: a double-precision matrix times a vector whose unit upper triangle it
     * walks row by row.
     */
    std::optional<Route> route(abi::sparse_task task, Op op, const MatrixView& mat, void* handle) {
        if (handle == nullptr) { return std::nullopt; }
        auto& held = *static_cast<Held*>(handle);
        const bool csc = mat.format == Format::csc;
        if (mat.format == Format::bsr && (task != abi::sparse_task::spmv || op != Op::no_trans)) { return std::nullopt; } // likewise
        if (task == abi::sparse_task::spmm && mat.kind == Kind::triangular) { return std::nullopt; }                      // not implemented
        if (task == abi::sparse_task::spmv && mat.dtype == Dtype::d && mat.kind == Kind::triangular && mat.diag == Diag::unit) {
            const bool by_rows = csc != (op == Op::no_trans);
            if (by_rows && (mat.fill == Fill::lower) == csc) { return std::nullopt; }
        }
        if (task != abi::sparse_task::spmm || !csc) { return Route{.matrix = held.own.matrix, .descr = held.own.descr, .op = aoclOp(op)}; }

        const auto on_view = transposedOp(mat, op);
        if (!on_view) { return std::nullopt; }
        const auto* const view = transposed(mat, held);
        if (view == nullptr) { return std::nullopt; }
        return Route{.matrix = view->matrix, .descr = view->descr, .op = aoclOp(*on_view)};
    }

    /** @brief The transposedView() of the CSC matrix @p mat, made when it is first needed; null when that fails. */
    const Native* transposed(const MatrixView& mat, Held& held) {
        if (held.view.matrix == nullptr) {
            drop(held.view);
            if (create(transposedView(mat), held.view) != kStatusSuccess) { return nullptr; }
        }
        return &held.view;
    }

    /** @brief The operand of a product or a sum as a CSR matrix, for CSC its transposedView(); null for one AOCL-Sparse doesn't take. */
    const Native* generalRows(const Operand& of) {
        if (of.handle == nullptr || of.mat.kind != Kind::general || of.mat.format == Format::bsr) { return nullptr; }
        auto& held = *static_cast<Held*>(of.handle);
        return of.mat.format == Format::csc ? transposed(of.mat, held) : &held.own;
    }

    /**
     * @brief Hand the arrays of the CSR matrix @p made, which this frees, to @p use.
     * @param made AOCL-Sparse's matrix.
     * @param as   What it is to be seen as: with format CSC, its rows are the columns.
     * @param use  Receives the view.
     * @return Whether AOCL-Sparse showed them.
     */
    Status show(Native& made, MatrixView as, const std::function<void(const MatrixView&)>& use) {
        const std::unique_ptr<Native, std::function<void(Native*)>> owned{&made, [this](Native* n) { drop(*n); }};
        return withValueType(as.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            auto* const read = typed<T>().export_csr;
            if (read == nullptr) { return Status::Unsupported; }
            Index rows = 0;
            Index cols = 0;
            Index nnz = 0;
            Index* offsets = nullptr;
            Index* indices = nullptr;
            T* values = nullptr;
            if (const int st = read(made.matrix, &as.base, &rows, &cols, &nnz, &offsets, &indices, &values); st != kStatusSuccess) {
                return fromAocl(st);
            }
            as.rows = as.format == Format::csc ? cols : rows;
            as.cols = as.format == Format::csc ? rows : cols;
            as.nnz = nnz;
            as.offsets = offsets;
            as.indices = indices;
            as.values = values;
            use(as);
            return Status::Ok;
        });
    }

    /** @brief Make an AOCL-Sparse matrix and its descriptor over @p mat's arrays; the caller drops @p made also on failure. */
    int create(const MatrixView& mat, Native& made) {
        for (const int st : {
                 common_.create_descr(&made.descr),
                 common_.set_base(made.descr, mat.base),
                 common_.set_type(made.descr, aoclType(mat)),
                 common_.set_fill(made.descr, mat.fill == Fill::upper ? kFillUpper : kFillLower),
                 common_.set_diag(made.descr, mat.diag == Diag::unit ? kDiagUnit : kDiagNonUnit),
             }) {
            if (st != kStatusSuccess) { return st; }
        }
        // AOCL-Sparse takes non-const pointers but does not modify the arrays in any call the Adapter makes.
        auto* offsets = const_cast<Index*>(static_cast<const Index*>(mat.offsets));
        auto* indices = const_cast<Index*>(static_cast<const Index*>(mat.indices));
        return withValueType(mat.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            const auto& calls = typed<T>();
            if (mat.format == Format::bsr) {
                if (calls.create_bsr == nullptr) { return kStatusNotImplemented; }
                const int size = mat.block_rows;
                return calls.create_bsr(&made.matrix, mat.base, aoclOrder(mat.block_layout), static_cast<Index>(mat.rows / size),
                                        static_cast<Index>(mat.cols / size), size, offsets, indices,
                                        const_cast<T*>(static_cast<const T*>(mat.values)), false);
            }
            auto* const call = mat.format == Format::csc ? calls.create_csc : calls.create_csr;
            return call(&made.matrix, mat.base, static_cast<Index>(mat.rows), static_cast<Index>(mat.cols), static_cast<Index>(mat.nnz),
                        offsets, indices, const_cast<T*>(static_cast<const T*>(mat.values)));
        });
    }

    /** @brief Free what create() made. */
    void drop(Native& made) {
        if (made.matrix != nullptr) { (void)common_.destroy(&made.matrix); }
        if (made.descr != nullptr) { (void)common_.destroy_descr(std::exchange(made.descr, nullptr)); }
    }
    /** @brief Free both. */
    void drop(Held& held) {
        drop(held.own);
        drop(held.view);
    }

    /**
     * @brief Make the requested thread count the calling thread's OpenMP one: AOCL-Sparse has no
     *        setting of its own and asks OpenMP in each call.
     */
    void applyThreads() const {
        thread_local int applied = 0;
        const int count = threads_.load(std::memory_order_relaxed);
        if (count == applied || count == 0 || omp_set_threads_ == nullptr) { return; }
        omp_set_threads_(count);
        applied = count;
    }

    /** @brief Look up the entry points in @p lib; loaded_ says whether every required one is there. */
    explicit AoclAdapter(providers::SharedLibrary& lib) {
        const auto find = [&lib]<class Fn>(Fn*& fn, const std::string& name) { fn = reinterpret_cast<Fn*>(lib.symbol(name.c_str())); };
        const std::string prefix = "aoclsparse_";
        loaded_ = true;
        for (const auto& [dtype, letter] : {
                 std::pair{Dtype::s, "s"},
                 std::pair{Dtype::d, "d"},
                 std::pair{Dtype::c, "c"},
                 std::pair{Dtype::z, "z"},
        }) {
            withValueType(dtype, [&]<class T>(std::type_identity<T> /*type*/) {
                auto& calls = typed<T>();
                find(calls.create_csr, prefix + "create_" + letter + "csr");
                find(calls.create_csc, prefix + "create_" + letter + "csc");
                find(calls.mv, prefix + letter + "mv");
                find(calls.mm, prefix + letter + "csrmm");
                find(calls.trsv, prefix + letter + "trsv");
                find(calls.trsm, prefix + letter + "trsm");
                find(calls.export_csr, prefix + "export_" + letter + "csr");
                find(calls.create_bsr, prefix + "create_" + letter + "bsr");
                find(calls.add, prefix + letter + "add");
                loaded_ = loaded_ && calls.complete();
            });
        }
        find(common_.destroy, prefix + "destroy");
        find(common_.create_descr, prefix + "create_mat_descr");
        find(common_.destroy_descr, prefix + "destroy_mat_descr");
        find(common_.set_base, prefix + "set_mat_index_base");
        find(common_.set_type, prefix + "set_mat_type");
        find(common_.set_fill, prefix + "set_mat_fill_mode");
        find(common_.set_diag, prefix + "set_mat_diag_type");
        find(common_.optimize, prefix + "optimize");
        find(common_.mv_hint, prefix + "set_mv_hint");
        find(common_.mm_hint, prefix + "set_mm_hint");
        find(common_.sv_hint, prefix + "set_sv_hint");
        find(common_.sm_hint, prefix + "set_sm_hint");
        find(common_.convert_csr, prefix + "convert_csr");
        find(common_.sp2m, prefix + "sp2m");
        find(omp_set_threads_, "omp_set_num_threads"); // in the library it links; none in a serial build
        loaded_ = loaded_ && common_.complete();
    }

    /** @brief The entry points for values of type @p T. */
    template <class T>
    TypedCalls<T, Index>& typed() {
        return std::get<TypedCalls<T, Index>>(typed_);
    }

    bool loaded_{false}; /**< the library has the entry points, at this width */
    std::tuple<TypedCalls<float, Index>, TypedCalls<double, Index>, TypedCalls<std::complex<float>, Index>,
               TypedCalls<std::complex<double>, Index>>
        typed_{};
    CommonCalls<Index> common_{};
    void (*omp_set_threads_)(int){nullptr};
    std::atomic<int> threads_{0}; /**< the requested count; 0 before there is one */
};

} // namespace

std::unique_ptr<Adapter> makeAoclAdapter(providers::SharedLibrary& lib, config::IndexWidth width) {
    return width == config::IndexWidth::ILP64 ? AoclAdapter<std::int64_t>::tryCreate(lib) : AoclAdapter<int>::tryCreate(lib);
}

} // namespace blasius::sparse
