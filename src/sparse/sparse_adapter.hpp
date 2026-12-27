// SPDX-License-Identifier: Apache-2.0
/**
 * @file sparse_adapter.hpp
 * @brief Sparse adapter interface.
 *
 * Vendor sparse APIs differ structurally (see docs/GPU_SPARSE.md), so
 * adapters implement this small interface over a common zero-copy matrix
 * view instead of a symbol-renaming dispatch. The reference provider is
 * always available; vendor providers may decline a matrix and creation
 * falls back to the reference. Adapters are held by the sparse Slots
 * (sparse_slots.hpp).
 *
 * Values, scalars and dense operands cross the interface as `void*` of the
 * matrix's datatype, so that one virtual function serves all four;
 * withValueType() turns the datatype back into a C++ type.
 */
#ifndef BLASIUS_SPARSE_SPARSE_ADAPTER_HPP
#define BLASIUS_SPARSE_SPARSE_ADAPTER_HPP
#include <complex>
#include <cstdint>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

#include "blasius/blasius_provider_spec.h"
#include "blasius/blasius_sparse.h"
#include "errors.hpp"
#include "library_registry.hpp"
#include "provider_config.hpp"

namespace blasius::sparse {

/** @brief Which form of the matrix an operation applies; an Adapter only sees members. */
using Op = abi::sparse_op;
/** @brief How a dense operand is stored; an Adapter only sees members. */
using Layout = abi::sparse_layout;
/** @brief What a matrix is about to be used for; an Adapter only sees valid hints. */
using Hint = abi::sparse_hint;
/** @brief A matrix's datatype; an Adapter only sees members. */
using Dtype = abi::sparse_dtype;
/** @brief How the arrays describe a matrix; an Adapter only sees members. */
using Format = abi::sparse_format;
/** @brief What a matrix's stored entries stand for; an Adapter only sees members. */
using Kind = abi::sparse_kind;
/** @brief The triangle read of a matrix that is not general; an Adapter only sees members. */
using Fill = abi::sparse_fill;
/** @brief Whether the diagonal of a matrix that is not general is stored; an Adapter only sees members. */
using Diag = abi::sparse_diag;

/**
 * @brief Call @p f with a `std::type_identity` of the C++ type of @p dtype: `float`, `double` or
 *        their `std::complex`.
 *
 * @code
 * withValueType(mat.dtype, [&]<class T>(std::type_identity<T>) { return sum(static_cast<const T*>(mat.values)); });
 * @endcode
 * @return What @p f returns, which must be one type for all four.
 */
template <class F>
decltype(auto) withValueType(Dtype dtype, F&& f) {
    switch (dtype) {
        case Dtype::s: return std::forward<F>(f)(std::type_identity<float>{});
        case Dtype::c: return std::forward<F>(f)(std::type_identity<std::complex<float>>{});
        case Dtype::z: return std::forward<F>(f)(std::type_identity<std::complex<double>>{});
        case Dtype::unset: // no matrix has it: creation refuses it
        case Dtype::d: break;
    }
    return std::forward<F>(f)(std::type_identity<double>{});
}

/**
 * @brief A borrowed matrix as its descriptor states it: the arrays, their types, and what the
 *        entries stand for.
 *
 * The arrays outlive the view. `offsets` and `indices` hold int32 or int64 integers according to
 * `width` and `index_width`, counted from `base`; `values` holds the datatype's.
 */
struct MatrixView {
    long long rows{0};            /**< number of rows */
    long long cols{0};            /**< number of columns */
    long long nnz{0};             /**< number of stored entries; BSR: of blocks */
    const void* offsets{nullptr}; /**< CSR: rows + 1 offsets; CSC: cols + 1; COO: nnz row indices; BSR: one per row of blocks + 1 */
    const void* indices{nullptr}; /**< nnz column indices; CSC: row indices; BSR: of blocks */
    const void* values{nullptr};  /**< nnz values; BSR: nnz blocks */
    Dtype dtype{Dtype::d};        /**< the type of the values and of every operand */
    config::IndexWidth width{config::IndexWidth::LP64};       /**< the integers in `offsets`, and the matrix's Slot */
    config::IndexWidth index_width{config::IndexWidth::LP64}; /**< the integers in `indices`; never wider than `width` */
    Format format{Format::csr};                               /**< how the arrays describe the matrix */
    int base{0};                                              /**< what the first row, column and offset are called: 0 or 1 */
    Kind kind{Kind::general};                                 /**< what the entries stand for */
    Fill fill{Fill::none};                                    /**< the triangle read; none exactly for a general matrix */
    Diag diag{Diag::non_unit};                                /**< whether the diagonal is stored */
    int block_rows{1};                                        /**< BSR: the rows of a block, which divide `rows`; else 1 */
    int block_cols{1};                                        /**< BSR: the columns of a block, which divide `cols`; else 1 */
    Layout block_layout{Layout::row_major};                   /**< BSR: how a block is stored */
};

/** @brief One of two sparse operands, as an Adapter gets it. */
struct Operand {
    const MatrixView& mat; /**< the matrix */
    void* handle;          /**< what the Adapter's createHandle() returned for it */
};

/**
 * @brief Call @p f with a `std::type_identity` of the integer types of @p mat's offsets and indices:
 *        `int` or `std::int64_t` each.
 * @return What @p f returns, which must be one type for every pair.
 */
template <class F>
decltype(auto) withIndexTypes(const MatrixView& mat, F&& f) {
    if (mat.width == config::IndexWidth::LP64) { return std::forward<F>(f)(std::type_identity<int>{}, std::type_identity<int>{}); }
    if (mat.index_width == config::IndexWidth::LP64) {
        return std::forward<F>(f)(std::type_identity<std::int64_t>{}, std::type_identity<int>{});
    }
    return std::forward<F>(f)(std::type_identity<std::int64_t>{}, std::type_identity<std::int64_t>{});
}

/**
 * @brief One sparse provider: the operations the sparse Surface needs, over a MatrixView.
 *
 * Vendor sparse libraries do not share an ABI the way BLAS providers do, so
 * each is wrapped in a small class rather than reached by renamed symbols
 * (see the file comment). An Adapter is created once per provider and lives
 * for the process: matrices keep a pointer to the one they were created on.
 *
 * An operation the provider lacks, or whose sizes it cannot take, returns
 * Status::Unsupported with the output untouched: the caller then runs it on the
 * Baseline provider, or does what `sparse.on_missing` says instead. An Adapter that needs a handle returns the same when it is
 * given a null one.
 */
class Adapter {
  public:
    virtual ~Adapter() = default;

    Adapter(const Adapter&) = delete;
    Adapter& operator=(const Adapter&) = delete;
    Adapter(Adapter&&) = delete;
    Adapter& operator=(Adapter&&) = delete;

    /** @brief The provider's name, as the configuration spells it ("reference", "mkl"). */
    [[nodiscard]] virtual const char* name() const = 0;

    /**
     * @brief The hardware this provider executes on (GLOSSARY: Backend).
     *
     * Every provider in scope runs on the CPU; no API accepts device pointers.
     */
    [[nodiscard]] virtual blasius_backend backend() const { return BLASIUS_BACKEND_CPU; }

    /**
     * @brief Deliver the requested thread count to the library this Adapter runs
     *        over, now and at each publish; the reference provider has none.
     *
     * One count covers every Slot, sparse included. The Adapters of the sparse Surface are
     * process-wide families (MKL's `MKL_Set_Num_Threads`), so one call covers every calling thread.
     */
    virtual void setNumThreads(int count) { (void)count; }

    /**
     * @brief Build an optional per-matrix acceleration structure.
     *
     * Returning a non-Ok status makes creation fall back to the Baseline provider, or do what
     * `sparse.on_missing` says instead.
     *
     * @param mat         The matrix; its arrays outlive the handle.
     * @param[out] handle Receives the structure, or nullptr when the Adapter keeps none.
     * @return Status::Ok, or why the Adapter declines the matrix.
     */
    virtual Status createHandle(const MatrixView& mat, void** handle) {
        (void)mat;
        *handle = nullptr;
        return Status::Ok;
    }
    /** @brief Free what createHandle() built, once; a null @p handle is nothing to free. */
    virtual void destroyHandle(void* handle) { (void)handle; }

    /**
     * @brief The caller changed the values in the matrix's array: make @p handle use them.
     *
     * This builds the handle again, which is right for every provider that may hold a copy. A
     * vendor's own update call is not used here: one is known to write into the caller's array.
     *
     * @param mat            The matrix, with its new values.
     * @param[in,out] handle What createHandle() returned; null when it could not be built again,
     *                       also when this throws.
     * @return Status::Ok, or why the Adapter declines the matrix now.
     */
    virtual Status valuesChanged(const MatrixView& mat, void** handle) {
        destroyHandle(std::exchange(*handle, nullptr));
        return createHandle(mat, handle);
    }

    /**
     * @brief Prepare for the calls @p hint describes; it must not change a result.
     * @return Status::Ok, also when there is nothing to prepare, or the provider's failure.
     */
    virtual Status optimize(const MatrixView& mat, void* handle, const Hint& hint) {
        (void)mat;
        (void)handle;
        (void)hint;
        return Status::Ok;
    }

    /**
     * @brief y = alpha * op(A) * x + beta * y (beta == 0: y is write-only).
     *
     * Every pointer is to the matrix's datatype.
     * @param op        Which form of A to apply.
     * @param[in] alpha Scale of op(A) * x.
     * @param mat       The matrix A.
     * @param handle    What createHandle() returned for @p mat.
     * @param[in] x     Dense vector of op(A)'s column count.
     * @param[in] beta  Scale of the old y.
     * @param[in,out] y Dense vector of op(A)'s row count.
     * @return Status::Ok, Status::Unsupported for a Gap, or the provider's failure.
     */
    virtual Status spmv(Op op, const void* alpha, const MatrixView& mat, void* handle, const void* x, const void* beta, void* y) = 0;

    /**
     * @brief C = alpha * op(A) * B + beta * C with dense B, C.
     *
     * Every pointer is to the matrix's datatype.
     * @param layout    How B and C are stored.
     * @param op        Which form of A to apply.
     * @param[in] alpha Scale of op(A) * B.
     * @param mat       The matrix A.
     * @param handle    What createHandle() returned for @p mat.
     * @param[in] b     Dense B.
     * @param ncols_b   Columns of B and of C.
     * @param ldb       Leading dimension of B, already checked.
     * @param[in] beta  Scale of the old C.
     * @param[in,out] c Dense C.
     * @param ldc       Leading dimension of C, already checked.
     * @return Status::Ok, Status::Unsupported for a Gap, or the provider's failure.
     */
    virtual Status spmm(Layout layout, Op op, const void* alpha, const MatrixView& mat, void* handle, const void* b, long long ncols_b,
                        long long ldb, const void* beta, void* c, long long ldc) = 0;

    /**
     * @brief Solve op(T) * x = alpha * b with a triangular matrix T whose diagonal has no zero.
     *
     * Every pointer is to the matrix's datatype. A Gap unless a provider overrides it.
     * @param op        Which form of T to solve with.
     * @param[in] alpha Scale of b.
     * @param mat       The matrix T, of Kind::triangular.
     * @param handle    What createHandle() returned for @p mat.
     * @param[in] b     Dense vector of T's row count.
     * @param[out] x    Dense vector of the same length.
     * @return Status::Ok, Status::Unsupported for a Gap, or the provider's failure.
     */
    virtual Status trsv(Op op, const void* alpha, const MatrixView& mat, void* handle, const void* b, void* x) {
        (void)op, (void)alpha, (void)mat, (void)handle, (void)b, (void)x;
        return Status::Unsupported;
    }

    /**
     * @brief Solve op(T) * X = alpha * B with dense B, X, under the rules of trsv().
     * @param layout    How B and X are stored.
     * @param op        Which form of T to solve with.
     * @param[in] alpha Scale of B.
     * @param mat       The matrix T, of Kind::triangular.
     * @param handle    What createHandle() returned for @p mat.
     * @param[in] b     Dense B.
     * @param ncols     Columns of B and of X.
     * @param ldb       Leading dimension of B, already checked.
     * @param[out] x    Dense X.
     * @param ldx       Leading dimension of X, already checked.
     * @return Status::Ok, Status::Unsupported for a Gap, or the provider's failure.
     */
    virtual Status trsm(Layout layout, Op op, const void* alpha, const MatrixView& mat, void* handle, const void* b, long long ncols,
                        long long ldb, void* x, long long ldx) {
        (void)layout, (void)op, (void)alpha, (void)mat, (void)handle, (void)b, (void)ncols, (void)ldb, (void)x, (void)ldx;
        return Status::Unsupported;
    }

    /**
     * @brief Make arrays that hold op(A)'s stored entries and show them to @p use.
     *
     * They may be in any format, in any order and repeat an entry: the caller puts them in order
     * (conversion.hpp). Entries that the matrix's attributes leave out may be there or not; the
     * attributes themselves are not applied. A Gap unless a provider overrides it.
     * @param op     Which form of A to store; a transposed one also has its attributes' triangle on
     *               the other side.
     * @param mat    The matrix A.
     * @param handle What createHandle() returned for @p mat.
     * @param use    Called once, when the arrays exist. Only the sizes, arrays, types and base of its
     *               argument mean anything, and only during the call.
     * @return Status::Ok, Status::Unsupported for a Gap, or the provider's failure.
     */
    virtual Status toCsr(Op op, const MatrixView& mat, void* handle, const std::function<void(const MatrixView&)>& use) {
        (void)op, (void)mat, (void)handle, (void)use;
        return Status::Unsupported;
    }

    /**
     * @brief Make op_a(A) * op_b(B) and show it to @p use, under the rules of toCsr() for what it shows.
     *
     * The result is a general matrix, to which the attributes of A and B have been applied. It has an
     * entry wherever the structure of A and B gives one, also when its value is zero. A Gap unless a
     * provider overrides it.
     * @param op_a Which form of A to multiply.
     * @param a    The matrix A.
     * @param op_b Which form of B to multiply.
     * @param b    The matrix B, of A's datatype and index widths. It may be A.
     * @param use  Called once, when the arrays exist.
     * @return Status::Ok, Status::Unsupported for a Gap, or the provider's failure.
     */
    virtual Status spgemm(Op op_a, const Operand& a, Op op_b, const Operand& b, const std::function<void(const MatrixView&)>& use) {
        (void)op_a, (void)a, (void)op_b, (void)b, (void)use;
        return Status::Unsupported;
    }

    /**
     * @brief Make alpha * op(A) + B and show it to @p use, under the rules of spgemm().
     * @param op        Which form of A to add.
     * @param[in] alpha Scale of op(A), of the matrices' datatype.
     * @param a         The matrix A.
     * @param b         The matrix B.
     * @param use       Called once, when the arrays exist.
     * @return Status::Ok, Status::Unsupported for a Gap, or the provider's failure.
     */
    virtual Status add(Op op, const void* alpha, const Operand& a, const Operand& b, const std::function<void(const MatrixView&)>& use) {
        (void)op, (void)alpha, (void)a, (void)b, (void)use;
        return Status::Unsupported;
    }

  protected:
    /** @brief Only concrete Adapters are created. */
    Adapter() = default;
};

/**
 * @brief Always-available plain-loop implementation of every format and operation (correctness baseline): the sparse Surface's
 *        Baseline provider, built in with no library behind it.
 */
Adapter& referenceProvider();

/**
 * @brief Whether a triangular matrix can't be solved with: its diagonal is stored and an entry of it
 *        is zero or missing.
 *
 * Reads every entry once. The libraries differ in what they do with such a matrix, so the C API
 * asks this before it asks any of them.
 */
[[nodiscard]] bool isSingular(const MatrixView& mat);

/**
 * @brief oneMKL inspector-executor adapter for matrices of @p width, over an already-opened MKL
 *        runtime; nullptr when the library lacks the sparse entry points.
 *
 * An MKL too old to have the 64-bit entry points gives an ILP64 Adapter that declines every matrix.
 * The library comes from the provider registry, so a dense Slot that selected the same file shares it.
 */
std::unique_ptr<Adapter> makeMklAdapter(providers::SharedLibrary& lib, config::IndexWidth width);

/**
 * @brief AOCL-Sparse adapter for matrices of @p width, over an already-opened library; nullptr when
 *        the library lacks the sparse entry points.
 *
 * A library built for the other width gives an Adapter that declines every matrix.
 */
std::unique_ptr<Adapter> makeAoclAdapter(providers::SharedLibrary& lib, config::IndexWidth width);

} // namespace blasius::sparse

#endif // BLASIUS_SPARSE_SPARSE_ADAPTER_HPP
