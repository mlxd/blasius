/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_sparse.h
 * @brief The sparse Surface: BLASius's own small C API for sparse matrices.
 *
 * Dense BLAS has a cross-vendor reference API to dispatch over (cblas.h,
 * lapacke.h); sparse has none. So BLASius owns this interface and maps it
 * onto providers through Adapters: a built-in reference implementation,
 * always available as the Shipped baseline, and vendor Adapters loaded at run
 * time (oneMKL and AOCL-Sparse; opt-in). Design background:
 * docs/GPU_SPARSE.md; the decisions behind the interface: ADR 0015.
 *
 * This API is experimental: it may change in any 0.x minor release.
 *
 * Provider selection: `BLASIUS_SPARSE_PROVIDER` = "reference" (the default),
 * "mkl" or "aocl" (`BLASIUS_SPARSE_BACKEND` is its deprecated older name).
 * The sparse Surface has its own Slot per index width, each with its own
 * Active provider, independent of the dense Surface.
 *
 * A matrix binds to the provider that is Active for its width when it is
 * created, and stays on it until destroyed, whatever later Swaps do: a
 * vendor's handle cannot move between providers.
 *
 * Three things can be missing: the provider a configuration names (it is
 * unknown or can't be loaded), support for a matrix (its provider declines it
 * at creation, e.g. for its index width), and an operation (a Gap: the matrix's
 * provider lacks it or can't take its sizes). The `sparse.on_missing` field
 * says what happens then, and `on_missing` while that is unset
 * (blasius_set_sparse_on_missing(), blasius_set_on_missing()):
 * - `baseline`, the default: the Baseline provider serves it, by default the
 *   reference provider, which serves everything and also stands in for a
 *   configured Baseline provider that can't. The call succeeds. A declined
 *   matrix is bound there for good (blasius_sparse_matrix_provider_name());
 *   for a Gap the matrix stays where it was,
 *   blasius_sparse_matrix_last_provider_name() names the provider that ran the
 *   operation, and the first such call per operation, provider and width logs
 *   a Warning (::BLASIUS_LOG_EVENT_GAP_ROUTED).
 * - `abort`: the create or operation call logs an Error and aborts.
 * - `status` (`sparse.on_missing` only): the call returns
 *   ::BLASIUS_SPARSE_UNSUPPORTED. A create leaves the handle NULL, an operation
 *   leaves its output untouched.
 *
 * Under `abort` and `status` no other provider is asked, so it makes no
 * difference what the Baseline provider has.
 *
 * Served today: CSR, CSC, COO and BSR in all four datatypes; general,
 * symmetric, Hermitian and triangular matrices; zero-based and one-based
 * indices; 32-bit or 64-bit offsets and indices, and 64-bit offsets with 32-bit
 * indices. A vendor provider may take fewer matrices than that: the reference
 * provider takes every one.
 *
 * The typed functions end in the datatype's BLAS letter: `s`, `d`, `c` or `z`.
 * A matrix's operations must have its datatype, else they return
 * ::BLASIUS_SPARSE_TYPE_MISMATCH and leave the output untouched; the matrix
 * knows its own index width, so operations have no `_64` form. As in CBLAS, a
 * complex scalar or array is a `void` pointer to pairs of `float` (`c`) or
 * `double` (`z`), real part first: `float _Complex` and `std::complex<float>`
 * both fit.
 *
 * Contract:
 * - Matrices are zero-copy views: the arrays (`row_ptr`, `col_ind` and
 *   `values` for CSR) must outlive the handle. The structure must not change
 *   while it lives. The values may: after changing them, call
 *   blasius_sparse_values_changed() on every handle over them before its next
 *   operation. A provider may keep its own copy, so without that call an
 *   operation may use the old values, the new ones or some of each, and still
 *   return ::BLASIUS_SPARSE_OK.
 * - Structure, for a CSR matrix with zero-based indices: `row_ptr[0] == 0`,
 *   `row_ptr[rows] == nnz`, `row_ptr` never decreases, and every column index
 *   is in `[0, cols)`. CSC is the same with rows and columns exchanged. COO has
 *   a row in `[0, rows)` and a column in `[0, cols)` for each entry. With
 *   one-based indices, every offset and index is one more. BSR is CSR whose
 *   rows, columns and entries are those of blocks, `block_rows` by `block_cols`
 *   each; a block's values are contiguous, in the order `block_layout` names,
 *   and all of them are entries, the zeros too. The entries of a
 *   row, a column or a COO matrix may be in any order (BSR: the blocks of a
 *   block row), and entries with the same row and column are summed. None of this is checked: a matrix that
 *   breaks it is undefined behaviour.
 * - A matrix that is not general is square, and is read from one triangle:
 *   entries in the other one are ignored, and so are those on a unit diagonal,
 *   also when they are inside a BSR block that the triangle or diagonal crosses.
 *   A diagonal entry that is not stored is zero. The stored diagonal of a
 *   Hermitian matrix must be real.
 * - One handle is used by one thread at a time, a `const` handle included: an
 *   operation may update what BLASius and the provider keep for it. Several
 *   handles over the same arrays, one per thread, are fine.
 * - The input and the output of an operation (`x` and `y`, `B` and `C`, `b` and
 *   `x`) must not overlap, nor may the output overlap the matrix's arrays.
 * - A new matrix is written in two steps into arrays the caller owns: a plan
 *   call (blasius_sparse_convert_plan(), blasius_sparse_convert_bsr_plan(),
 *   blasius_sparse_spgemm_plan(), blasius_sparse_add_plan_d()) says how many
 *   entries it has, and blasius_sparse_plan_fill() writes them.
 * - `alpha == 0` does not promise that a NaN or an infinity in the matrix or
 *   the input is ignored: it may reach the output.
 * - Unlike the dense CBLAS and LAPACKE routines, every operation returns a
 *   status: this API is BLASius's own, so it has a real error channel.
 * - A 64-bit index is ::blasius_int64, as on the dense ILP64 surface:
 *   `int64_t` unless the Consumer defines `BLASIUS_INT64`.
 *
 * @code
 * // A 2x2 identity in CSR, then y = A * x.
 * const int row_ptr[] = {0, 1, 2}, col_ind[] = {0, 1};
 * double values[] = {1.0, 1.0}, x[] = {3.0, 4.0};
 * double y[2];
 * blasius_sparse_mat* a = NULL;
 * if (blasius_sparse_create_csr_d(&a, 2, 2, 2, row_ptr, col_ind, values) == BLASIUS_SPARSE_OK) {
 *     blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, a, x, 0.0, y);
 *     values[0] = 5.0; // new values in the same structure
 *     blasius_sparse_values_changed(a);
 *     blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, a, x, 0.0, y);
 *     blasius_sparse_destroy(a);
 * }
 * @endcode
 */
/* Generated from abi/sparse.hpp by tools/gen_c_headers.py: do not edit (docs/DEVELOPMENT.md). */
#ifndef BLASIUS_SPARSE_H
#define BLASIUS_SPARSE_H

#include "blasius_export.h"
#include "blasius_int.h"
#include "blasius_width.h"

#ifdef __cplusplus
#include "abi/c_enumerator.hpp"
#include "abi/sparse.hpp"

using blasius_sparse_mat = ::blasius::abi::sparse_mat;
using blasius_sparse_plan = ::blasius::abi::sparse_plan;
using blasius_sparse_status = ::blasius::abi::sparse_status;
constexpr ::blasius::abi::c_enumerator<blasius_sparse_status> BLASIUS_SPARSE_OK(blasius_sparse_status::ok);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_status> BLASIUS_SPARSE_INVALID_ARG(blasius_sparse_status::invalid_arg);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_status> BLASIUS_SPARSE_UNSUPPORTED(blasius_sparse_status::unsupported);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_status> BLASIUS_SPARSE_PROVIDER_FAILURE(blasius_sparse_status::provider_failure);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_status> BLASIUS_SPARSE_ALLOC_FAILED(blasius_sparse_status::alloc_failed);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_status> BLASIUS_SPARSE_TYPE_MISMATCH(blasius_sparse_status::type_mismatch);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_status> BLASIUS_SPARSE_SINGULAR(blasius_sparse_status::singular);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_status> BLASIUS_SPARSE_OVERFLOW(blasius_sparse_status::overflow);
using blasius_sparse_op = ::blasius::abi::sparse_op;
constexpr ::blasius::abi::c_enumerator<blasius_sparse_op> BLASIUS_SPARSE_NO_TRANS(blasius_sparse_op::no_trans);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_op> BLASIUS_SPARSE_TRANS(blasius_sparse_op::trans);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_op> BLASIUS_SPARSE_CONJ_TRANS(blasius_sparse_op::conj_trans);
using blasius_sparse_layout = ::blasius::abi::sparse_layout;
constexpr ::blasius::abi::c_enumerator<blasius_sparse_layout> BLASIUS_SPARSE_LAYOUT_UNSET(blasius_sparse_layout::layout_unset);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_layout> BLASIUS_SPARSE_ROW_MAJOR(blasius_sparse_layout::row_major);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_layout> BLASIUS_SPARSE_COL_MAJOR(blasius_sparse_layout::col_major);
using blasius_sparse_format = ::blasius::abi::sparse_format;
constexpr ::blasius::abi::c_enumerator<blasius_sparse_format> BLASIUS_SPARSE_FORMAT_CSR(blasius_sparse_format::csr);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_format> BLASIUS_SPARSE_FORMAT_CSC(blasius_sparse_format::csc);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_format> BLASIUS_SPARSE_FORMAT_COO(blasius_sparse_format::coo);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_format> BLASIUS_SPARSE_FORMAT_BSR(blasius_sparse_format::bsr);
using blasius_sparse_dtype = ::blasius::abi::sparse_dtype;
constexpr ::blasius::abi::c_enumerator<blasius_sparse_dtype> BLASIUS_SPARSE_DTYPE_UNSET(blasius_sparse_dtype::unset);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_dtype> BLASIUS_SPARSE_DTYPE_S(blasius_sparse_dtype::s);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_dtype> BLASIUS_SPARSE_DTYPE_D(blasius_sparse_dtype::d);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_dtype> BLASIUS_SPARSE_DTYPE_C(blasius_sparse_dtype::c);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_dtype> BLASIUS_SPARSE_DTYPE_Z(blasius_sparse_dtype::z);
using blasius_sparse_kind = ::blasius::abi::sparse_kind;
constexpr ::blasius::abi::c_enumerator<blasius_sparse_kind> BLASIUS_SPARSE_KIND_GENERAL(blasius_sparse_kind::general);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_kind> BLASIUS_SPARSE_KIND_SYMMETRIC(blasius_sparse_kind::symmetric);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_kind> BLASIUS_SPARSE_KIND_HERMITIAN(blasius_sparse_kind::hermitian);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_kind> BLASIUS_SPARSE_KIND_TRIANGULAR(blasius_sparse_kind::triangular);
using blasius_sparse_fill = ::blasius::abi::sparse_fill;
constexpr ::blasius::abi::c_enumerator<blasius_sparse_fill> BLASIUS_SPARSE_FILL_NONE(blasius_sparse_fill::none);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_fill> BLASIUS_SPARSE_FILL_LOWER(blasius_sparse_fill::lower);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_fill> BLASIUS_SPARSE_FILL_UPPER(blasius_sparse_fill::upper);
using blasius_sparse_diag = ::blasius::abi::sparse_diag;
constexpr ::blasius::abi::c_enumerator<blasius_sparse_diag> BLASIUS_SPARSE_DIAG_NON_UNIT(blasius_sparse_diag::non_unit);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_diag> BLASIUS_SPARSE_DIAG_UNIT(blasius_sparse_diag::unit);
using blasius_sparse_task = ::blasius::abi::sparse_task;
constexpr ::blasius::abi::c_enumerator<blasius_sparse_task> BLASIUS_SPARSE_TASK_UNSET(blasius_sparse_task::unset);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_task> BLASIUS_SPARSE_TASK_SPMV(blasius_sparse_task::spmv);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_task> BLASIUS_SPARSE_TASK_SPMM(blasius_sparse_task::spmm);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_task> BLASIUS_SPARSE_TASK_TRSV(blasius_sparse_task::trsv);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_task> BLASIUS_SPARSE_TASK_TRSM(blasius_sparse_task::trsm);
using blasius_sparse_desc = ::blasius::abi::sparse_desc;
using blasius_sparse_hint = ::blasius::abi::sparse_hint;
#else

/**
 * @brief An opaque sparse matrix handle: a view of caller-owned arrays, bound
 *        to one sparse provider.
 */
typedef struct blasius_sparse_mat_s blasius_sparse_mat;

/**
 * @brief An opaque result that is not stored yet: a new sparse matrix, computed
 *        and waiting for the caller's arrays.
 */
typedef struct blasius_sparse_plan_s blasius_sparse_plan;

/** @brief What a sparse call did. */
typedef enum blasius_sparse_status {
    BLASIUS_SPARSE_OK = 0,          /**< Success. */
    BLASIUS_SPARSE_INVALID_ARG = 1, /**< A null pointer, a bad dimension, or an enum argument that is not a member. */
    BLASIUS_SPARSE_UNSUPPORTED =
        2, /**< No provider serves this matrix or operation, or `sparse.on_missing` is `status` and its own does not. */
    BLASIUS_SPARSE_PROVIDER_FAILURE = 3, /**< The provider library reported an error, or BLASius failed internally. */
    BLASIUS_SPARSE_ALLOC_FAILED = 4,     /**< Out of memory. */
    BLASIUS_SPARSE_TYPE_MISMATCH = 5,    /**< The operation's datatype or index widths are not the matrix's. */
    BLASIUS_SPARSE_SINGULAR = 6,         /**< A triangular solve met a zero on the diagonal. */
    BLASIUS_SPARSE_OVERFLOW = 7,         /**< A new matrix would have more entries than its 32-bit offsets can count. */
} blasius_sparse_status;

/** @brief Which form of the matrix an operation applies: `op(A)`. */
typedef enum blasius_sparse_op {
    BLASIUS_SPARSE_NO_TRANS = 0,   /**< `op(A) = A`. */
    BLASIUS_SPARSE_TRANS = 1,      /**< `op(A) = A^T`. */
    BLASIUS_SPARSE_CONJ_TRANS = 2, /**< `op(A) = A^H`; the same as `A^T` for a real matrix. */
} blasius_sparse_op;

/** @brief How a dense matrix argument is stored; the values are CBLAS's and LAPACKE's. */
typedef enum blasius_sparse_layout {
    BLASIUS_SPARSE_LAYOUT_UNSET = 0, /**< Not stated; refused where a layout is required. */
    BLASIUS_SPARSE_ROW_MAJOR = 101,  /**< Rows are contiguous; the leading dimension is at least the number of columns. */
    BLASIUS_SPARSE_COL_MAJOR = 102,  /**< Columns are contiguous; the leading dimension is at least the number of rows. */
} blasius_sparse_layout;

/** @brief How the arrays of a ::blasius_sparse_desc describe the matrix. */
typedef enum blasius_sparse_format {
    BLASIUS_SPARSE_FORMAT_CSR = 0, /**< Compressed rows: `offsets` holds `rows + 1` row offsets, `indices` the column of each entry. */
    BLASIUS_SPARSE_FORMAT_CSC = 1, /**< Compressed columns: `offsets` holds `cols + 1` column offsets, `indices` the row of each entry. */
    BLASIUS_SPARSE_FORMAT_COO = 2, /**< Coordinates: `offsets` holds the row of each entry, `indices` its column. */
    BLASIUS_SPARSE_FORMAT_BSR =
        3, /**< Compressed rows of dense blocks: `offsets` counts blocks by block row, `indices` holds each one's block column. */
} blasius_sparse_format;

/** @brief A matrix's datatype, by its BLAS letter. */
typedef enum blasius_sparse_dtype {
    BLASIUS_SPARSE_DTYPE_UNSET = 0, /**< Not stated; refused, since a matrix has no default datatype. */
    BLASIUS_SPARSE_DTYPE_S = 1,     /**< Single precision. */
    BLASIUS_SPARSE_DTYPE_D = 2,     /**< Double precision. */
    BLASIUS_SPARSE_DTYPE_C = 3,     /**< Single-precision complex. */
    BLASIUS_SPARSE_DTYPE_Z = 4,     /**< Double-precision complex. */
} blasius_sparse_dtype;

/** @brief What the stored entries stand for. */
typedef enum blasius_sparse_kind {
    BLASIUS_SPARSE_KIND_GENERAL = 0,    /**< The whole matrix. */
    BLASIUS_SPARSE_KIND_SYMMETRIC = 1,  /**< A symmetric matrix, by one of its triangles. */
    BLASIUS_SPARSE_KIND_HERMITIAN = 2,  /**< A Hermitian matrix, by one of its triangles; the same as symmetric for a real one. */
    BLASIUS_SPARSE_KIND_TRIANGULAR = 3, /**< A triangular matrix: one triangle, and zeros in the other. */
} blasius_sparse_kind;

/** @brief Which triangle of a matrix that is not general is read. */
typedef enum blasius_sparse_fill {
    BLASIUS_SPARSE_FILL_NONE = 0,  /**< A general matrix: no triangle. */
    BLASIUS_SPARSE_FILL_LOWER = 1, /**< The lower triangle, with the diagonal. */
    BLASIUS_SPARSE_FILL_UPPER = 2, /**< The upper triangle, with the diagonal. */
} blasius_sparse_fill;

/** @brief Whether the diagonal of a matrix that is not general is stored. */
typedef enum blasius_sparse_diag {
    BLASIUS_SPARSE_DIAG_NON_UNIT = 0, /**< The diagonal is read from the entries. */
    BLASIUS_SPARSE_DIAG_UNIT = 1,     /**< The diagonal is all ones and is not read. */
} blasius_sparse_diag;

/** @brief The operation a ::blasius_sparse_hint is about. */
typedef enum blasius_sparse_task {
    BLASIUS_SPARSE_TASK_UNSET = 0, /**< Not stated; refused, since a hint has no default operation. */
    BLASIUS_SPARSE_TASK_SPMV = 1,  /**< Sparse matrix times vector. */
    BLASIUS_SPARSE_TASK_SPMM = 2,  /**< Sparse matrix times dense matrix. */
    BLASIUS_SPARSE_TASK_TRSV = 3,  /**< Triangular solve with one right-hand side. */
    BLASIUS_SPARSE_TASK_TRSM = 4,  /**< Triangular solve with a dense matrix of right-hand sides. */
} blasius_sparse_task;

/**
 * @brief A sparse matrix as the caller stores it, for blasius_sparse_create().
 *
 * Zero-initialise it, then set what applies: zero means CSR, 32-bit indices,
 * zero-based, general. Only `dtype` has no default.
 *
 * The matrix belongs to the ILP64 Slot when `offset_width` is
 * ::BLASIUS_WIDTH_ILP64, else to the LP64 one, where `rows`, `cols` and `nnz`
 * must fit an `int`. With 64-bit offsets and 32-bit indices, the dimension
 * that `indices` counts must fit an `int`, and `nnz` need not.
 *
 * BSR also takes the shape and the layout of its blocks. A block may be any
 * shape that divides the matrix; vendor libraries take square ones only.
 *
 * @code
 * // The lower triangle of a symmetric 3x3 matrix, as COO.
 * const int row[] = {0, 1, 1, 2}, col[] = {0, 0, 1, 2};
 * const double val[] = {4.0, 1.0, 5.0, 6.0};
 * blasius_sparse_desc d = {0};
 * d.format = BLASIUS_SPARSE_FORMAT_COO;
 * d.dtype = BLASIUS_SPARSE_DTYPE_D;
 * d.kind = BLASIUS_SPARSE_KIND_SYMMETRIC;
 * d.fill = BLASIUS_SPARSE_FILL_LOWER;
 * d.rows = d.cols = 3;
 * d.nnz = 4;
 * d.offsets = row;
 * d.indices = col;
 * d.values = val;
 * @endcode
 */
typedef struct blasius_sparse_desc {
    blasius_sparse_format format;       /**< The storage format. */
    blasius_sparse_dtype dtype;         /**< The type `values` points to; required. */
    blasius_width offset_width;         /**< The integer type `offsets` points to. */
    blasius_width index_width;          /**< The integer type `indices` points to; never wider than `offset_width`. */
    int index_base;                     /**< 0 or 1: what the first row, column and offset are called. */
    blasius_sparse_kind kind;           /**< What the stored entries stand for. */
    blasius_sparse_fill fill;           /**< The triangle read; ::BLASIUS_SPARSE_FILL_NONE for a general matrix, and only for one. */
    blasius_sparse_diag diag;           /**< Whether the diagonal is stored; zero for a general matrix. */
    int block_rows;                     /**< BSR: the rows of a block, a divisor of `rows`; zero otherwise. */
    int block_cols;                     /**< BSR: the columns of a block, a divisor of `cols`; zero otherwise. */
    blasius_sparse_layout block_layout; /**< BSR: how each block is stored, required; zero otherwise. */
    blasius_int64 rows;                 /**< The number of rows, counted in entries for BSR too. */
    blasius_int64 cols;                 /**< The number of columns, counted in entries for BSR too. */
    blasius_int64 nnz;                  /**< The number of stored entries; for BSR, of stored blocks. */
    const void* offsets;                /**< Borrowed: the offsets (COO: `nnz` row indices). */
    const void* indices;                /**< Borrowed: the indices. */
    const void* values;                 /**< Borrowed: the values, of type `dtype`. */
} blasius_sparse_desc;

/**
 * @brief What a matrix is about to be used for, for blasius_sparse_optimize().
 *
 * Zero-initialise it, then set what applies.
 */
typedef struct blasius_sparse_hint {
    blasius_sparse_task task;     /**< The operation; required. */
    blasius_sparse_op op;         /**< The `op` it will be called with. */
    blasius_sparse_layout layout; /**< `spmm` and `trsm` only: the layout of the dense matrices. */
    blasius_int64 ncols;          /**< `spmm` and `trsm` only: the columns of the dense matrices, at least 1. */
    blasius_int64 expected_calls; /**< About how many such calls will follow, at least 1. */
} blasius_sparse_hint;

/**
 * @brief A human-readable name for a sparse status.
 * @param status The status to name.
 * @return A static string; never NULL.
 */
BLASIUS_API const char* blasius_sparse_status_string(blasius_sparse_status status);

/**
 * @brief The Active sparse provider for an index width: the one a matrix
 *        created now would bind to.
 *
 * The provider may still decline an individual matrix (see
 * blasius_sparse_matrix_provider_name()).
 *
 * @param width The index width.
 * @return "reference", "mkl", ...; valid for the life of the process. NULL
 *         when `width` is not a ::blasius_width member (any `int`, from C
 *         or C++), when the configured provider can't be used and
 *         `sparse.on_missing` is `abort` or `status`, or when the first use of
 *         the Slot runs out of memory. This query never aborts.
 */
BLASIUS_API const char* blasius_sparse_provider_name(blasius_width width);

/**
 * @brief The provider a matrix is bound to.
 * @param[in] mat The matrix.
 * @return The provider that was Active when `mat` was created, or the Baseline
 *         provider when that provider declined it; NULL for a NULL matrix.
 *         Valid for the life of the process.
 */
BLASIUS_API const char* blasius_sparse_matrix_provider_name(const blasius_sparse_mat* mat);

/**
 * @brief The provider that ran the last operation on a matrix.
 *
 * It differs from blasius_sparse_matrix_provider_name() exactly when that
 * provider lacks the operation, or cannot take its sizes, and the Baseline
 * provider served the call instead.
 *
 * @param[in] mat The matrix.
 * @return The provider of the last operation that succeeded; NULL before the
 *         first one, and for a NULL matrix. Valid for the life of the process.
 */
BLASIUS_API const char* blasius_sparse_matrix_last_provider_name(const blasius_sparse_mat* mat);

/**
 * @brief Create a matrix view from a descriptor.
 *
 * The arrays are borrowed, not copied, under the rules in the file comment;
 * their structure is not checked. `desc` itself is not kept.
 *
 * @code
 * blasius_sparse_desc d = {0}; // CSR, 32-bit indices, zero-based, general
 * d.dtype = BLASIUS_SPARSE_DTYPE_D;
 * d.rows = 3;
 * d.cols = 3;
 * d.nnz = 5;
 * d.offsets = row_ptr;
 * d.indices = col_ind;
 * d.values = values;
 * blasius_sparse_mat* a = NULL;
 * blasius_sparse_status st = blasius_sparse_create(&a, &d);
 * @endcode
 *
 * @param[out] mat  Receives the new handle, or NULL on failure; release it
 *                  with blasius_sparse_destroy().
 * @param[in]  desc The matrix.
 * @return ::BLASIUS_SPARSE_OK, or why not: ::BLASIUS_SPARSE_INVALID_ARG for a
 *         descriptor that is not valid, ::BLASIUS_SPARSE_UNSUPPORTED for a
 *         valid one whose provider declines it (or can't be used) while
 *         `sparse.on_missing` is `status`,
 *         ::BLASIUS_SPARSE_ALLOC_FAILED when out of memory.
 */
BLASIUS_API blasius_sparse_status blasius_sparse_create(blasius_sparse_mat** mat, const blasius_sparse_desc* desc);

/**
 * @brief Create a double-precision CSR matrix view with 32-bit indices (LP64):
 *        the short form of blasius_sparse_create().
 *
 * @param[out] mat     Receives the new handle, or NULL on failure; release it
 *                     with blasius_sparse_destroy().
 * @param      rows    The number of rows.
 * @param      cols    The number of columns.
 * @param      nnz     The number of stored entries.
 * @param[in]  row_ptr `rows + 1` offsets into `col_ind` and `values`.
 * @param[in]  col_ind `nnz` column indices, zero-based.
 * @param[in]  values  `nnz` values.
 * @return ::BLASIUS_SPARSE_OK, or why not: ::BLASIUS_SPARSE_INVALID_ARG for a
 *         bad argument, else as blasius_sparse_create().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_create_csr_d(blasius_sparse_mat** mat, int rows, int cols, int nnz, const int* row_ptr,
                                                              const int* col_ind, const double* values);

/**
 * @brief Create a double-precision CSR matrix view with 64-bit indices
 *        (ILP64), under the same rules as blasius_sparse_create_csr_d().
 * @param[out] mat     Receives the new handle.
 * @param      rows    The number of rows.
 * @param      cols    The number of columns.
 * @param      nnz     The number of stored entries.
 * @param[in]  row_ptr `rows + 1` offsets.
 * @param[in]  col_ind `nnz` column indices, zero-based.
 * @param[in]  values  `nnz` values.
 * @return As blasius_sparse_create_csr_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_create_csr_d_64(blasius_sparse_mat** mat, blasius_int64 rows, blasius_int64 cols,
                                                                 blasius_int64 nnz, const blasius_int64* row_ptr,
                                                                 const blasius_int64* col_ind, const double* values);

/**
 * @brief Create a single-precision CSR matrix view with 32-bit indices
 *        (LP64), under the same rules as blasius_sparse_create_csr_d().
 * @param[out] mat     Receives the new handle.
 * @param      rows    The number of rows.
 * @param      cols    The number of columns.
 * @param      nnz     The number of stored entries.
 * @param[in]  row_ptr `rows + 1` offsets.
 * @param[in]  col_ind `nnz` column indices, zero-based.
 * @param[in]  values  `nnz` values.
 * @return As blasius_sparse_create_csr_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_create_csr_s(blasius_sparse_mat** mat, int rows, int cols, int nnz, const int* row_ptr,
                                                              const int* col_ind, const float* values);

/**
 * @brief Create a single-precision CSR matrix view with 64-bit indices
 *        (ILP64), under the same rules as blasius_sparse_create_csr_d().
 * @param[out] mat     Receives the new handle.
 * @param      rows    The number of rows.
 * @param      cols    The number of columns.
 * @param      nnz     The number of stored entries.
 * @param[in]  row_ptr `rows + 1` offsets.
 * @param[in]  col_ind `nnz` column indices, zero-based.
 * @param[in]  values  `nnz` values.
 * @return As blasius_sparse_create_csr_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_create_csr_s_64(blasius_sparse_mat** mat, blasius_int64 rows, blasius_int64 cols,
                                                                 blasius_int64 nnz, const blasius_int64* row_ptr,
                                                                 const blasius_int64* col_ind, const float* values);

/**
 * @brief Create a single-precision complex CSR matrix view with 32-bit indices
 *        (LP64), under the same rules as blasius_sparse_create_csr_d().
 * @param[out] mat     Receives the new handle.
 * @param      rows    The number of rows.
 * @param      cols    The number of columns.
 * @param      nnz     The number of stored entries.
 * @param[in]  row_ptr `rows + 1` offsets.
 * @param[in]  col_ind `nnz` column indices, zero-based.
 * @param[in]  values  `nnz` complex values (see the file comment).
 * @return As blasius_sparse_create_csr_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_create_csr_c(blasius_sparse_mat** mat, int rows, int cols, int nnz, const int* row_ptr,
                                                              const int* col_ind, const void* values);

/**
 * @brief Create a single-precision complex CSR matrix view with 64-bit indices
 *        (ILP64), under the same rules as blasius_sparse_create_csr_d().
 * @param[out] mat     Receives the new handle.
 * @param      rows    The number of rows.
 * @param      cols    The number of columns.
 * @param      nnz     The number of stored entries.
 * @param[in]  row_ptr `rows + 1` offsets.
 * @param[in]  col_ind `nnz` column indices, zero-based.
 * @param[in]  values  `nnz` complex values (see the file comment).
 * @return As blasius_sparse_create_csr_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_create_csr_c_64(blasius_sparse_mat** mat, blasius_int64 rows, blasius_int64 cols,
                                                                 blasius_int64 nnz, const blasius_int64* row_ptr,
                                                                 const blasius_int64* col_ind, const void* values);

/**
 * @brief Create a double-precision complex CSR matrix view with 32-bit indices
 *        (LP64), under the same rules as blasius_sparse_create_csr_d().
 * @param[out] mat     Receives the new handle.
 * @param      rows    The number of rows.
 * @param      cols    The number of columns.
 * @param      nnz     The number of stored entries.
 * @param[in]  row_ptr `rows + 1` offsets.
 * @param[in]  col_ind `nnz` column indices, zero-based.
 * @param[in]  values  `nnz` complex values (see the file comment).
 * @return As blasius_sparse_create_csr_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_create_csr_z(blasius_sparse_mat** mat, int rows, int cols, int nnz, const int* row_ptr,
                                                              const int* col_ind, const void* values);

/**
 * @brief Create a double-precision complex CSR matrix view with 64-bit indices
 *        (ILP64), under the same rules as blasius_sparse_create_csr_d().
 * @param[out] mat     Receives the new handle.
 * @param      rows    The number of rows.
 * @param      cols    The number of columns.
 * @param      nnz     The number of stored entries.
 * @param[in]  row_ptr `rows + 1` offsets.
 * @param[in]  col_ind `nnz` column indices, zero-based.
 * @param[in]  values  `nnz` complex values (see the file comment).
 * @return As blasius_sparse_create_csr_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_create_csr_z_64(blasius_sparse_mat** mat, blasius_int64 rows, blasius_int64 cols,
                                                                 blasius_int64 nnz, const blasius_int64* row_ptr,
                                                                 const blasius_int64* col_ind, const void* values);

/**
 * @brief Tell a matrix that the caller changed the values in its `values`
 *        array.
 *
 * Every later operation uses the new values. The provider's own form of the
 * matrix is built again, so this costs about what creation does, and whatever
 * blasius_sparse_optimize() prepared is gone: call that again if it is still
 * worth its cost. The offsets and indices must not have changed.
 *
 * @param[in] mat The matrix.
 * @return ::BLASIUS_SPARSE_OK, or ::BLASIUS_SPARSE_INVALID_ARG for NULL. On
 *         any other status the provider could not take the matrix again; the
 *         matrix stays usable, and each later operation is one its provider
 *         lacks: by default the Baseline provider serves it from the new values.
 */
BLASIUS_API blasius_sparse_status blasius_sparse_values_changed(blasius_sparse_mat* mat);

/**
 * @brief Let the matrix's provider prepare for calls to come.
 *
 * A provider may analyse the matrix and keep a private copy in a faster form,
 * which costs time and memory now. It never changes a result, and BLASius
 * never does it unasked. A provider with nothing to prepare, the reference
 * provider among them, returns ::BLASIUS_SPARSE_OK. Several hints may be given
 * one after another.
 *
 * @code
 * blasius_sparse_hint h = {0};
 * h.task = BLASIUS_SPARSE_TASK_SPMV;
 * h.op = BLASIUS_SPARSE_NO_TRANS;
 * h.expected_calls = 1000;
 * blasius_sparse_optimize(a, &h);
 * @endcode
 *
 * @param[in] mat  The matrix.
 * @param[in] hint The calls to prepare for.
 * @return ::BLASIUS_SPARSE_OK, or why not: ::BLASIUS_SPARSE_INVALID_ARG for a
 *         NULL pointer or a hint that is not valid, such as a triangular solve
 *         with a matrix that is not triangular. After any other status the
 *         matrix is as usable as before.
 */
BLASIUS_API blasius_sparse_status blasius_sparse_optimize(blasius_sparse_mat* mat, const blasius_sparse_hint* hint);

/**
 * @brief Release a matrix handle (never the borrowed arrays).
 * @param[in] mat The handle; unusable afterwards.
 * @return ::BLASIUS_SPARSE_OK, or ::BLASIUS_SPARSE_INVALID_ARG for NULL.
 */
BLASIUS_API blasius_sparse_status blasius_sparse_destroy(blasius_sparse_mat* mat);

/**
 * @brief Sparse matrix times vector: `y = alpha * op(A) * x + beta * y`, in
 *        double precision.
 * @param      op    Which form of `A` to apply. Any `int` that is not a member
 *                   (from C, or a cast in C++) is ::BLASIUS_SPARSE_INVALID_ARG.
 * @param      alpha Scales `op(A) * x`.
 * @param[in]  mat   The matrix `A`.
 * @param[in]  x     `op(A)`-columns entries.
 * @param      beta  Scales `y`; 0 makes `y` write-only (BLAS convention).
 * @param[in,out] y  `op(A)`-rows entries; must not overlap `x`.
 * @return ::BLASIUS_SPARSE_OK, or why not: ::BLASIUS_SPARSE_INVALID_ARG for
 *         a NULL pointer or an `op` that is not a ::blasius_sparse_op member,
 *         ::BLASIUS_SPARSE_TYPE_MISMATCH for a matrix of another datatype,
 *         both with `y` untouched.
 */
BLASIUS_API blasius_sparse_status blasius_sparse_spmv_d(blasius_sparse_op op, double alpha, const blasius_sparse_mat* mat, const double* x,
                                                        double beta, double* y);

/**
 * @brief Sparse matrix times vector: `y = alpha * op(A) * x + beta * y`, in
 *        single precision. Otherwise blasius_sparse_spmv_d().
 * @param      op    Which form of `A` to apply.
 * @param      alpha Scales `op(A) * x`.
 * @param[in]  mat   The matrix `A`.
 * @param[in]  x     `op(A)`-columns entries.
 * @param      beta  Scales `y`; 0 makes `y` write-only.
 * @param[in,out] y  `op(A)`-rows entries; must not overlap `x`.
 * @return As blasius_sparse_spmv_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_spmv_s(blasius_sparse_op op, float alpha, const blasius_sparse_mat* mat, const float* x,
                                                        float beta, float* y);

/**
 * @brief Sparse matrix times vector: `y = alpha * op(A) * x + beta * y`, in
 *        single-precision complex. Otherwise blasius_sparse_spmv_d().
 * @param      op    Which form of `A` to apply.
 * @param[in]  alpha Scales `op(A) * x` (a pointer to one complex value).
 * @param[in]  mat   The matrix `A`.
 * @param[in]  x     `op(A)`-columns entries.
 * @param[in]  beta  Scales `y`; 0 makes `y` write-only.
 * @param[in,out] y  `op(A)`-rows entries; must not overlap `x`.
 * @return As blasius_sparse_spmv_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_spmv_c(blasius_sparse_op op, const void* alpha, const blasius_sparse_mat* mat,
                                                        const void* x, const void* beta, void* y);

/**
 * @brief Sparse matrix times vector: `y = alpha * op(A) * x + beta * y`, in
 *        double-precision complex. Otherwise blasius_sparse_spmv_d().
 * @param      op    Which form of `A` to apply.
 * @param[in]  alpha Scales `op(A) * x` (a pointer to one complex value).
 * @param[in]  mat   The matrix `A`.
 * @param[in]  x     `op(A)`-columns entries.
 * @param[in]  beta  Scales `y`; 0 makes `y` write-only.
 * @param[in,out] y  `op(A)`-rows entries; must not overlap `x`.
 * @return As blasius_sparse_spmv_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_spmv_z(blasius_sparse_op op, const void* alpha, const blasius_sparse_mat* mat,
                                                        const void* x, const void* beta, void* y);

/**
 * @brief Sparse matrix times dense matrix: `C = alpha * op(A) * B + beta * C`,
 *        in double precision.
 * @param      layout How `B` and `C` are stored. Any `int` that is not a
 *                    member is ::BLASIUS_SPARSE_INVALID_ARG.
 * @param      op     Which form of `A` to apply; the same rule.
 * @param      alpha  Scales `op(A) * B`.
 * @param[in]  mat    The matrix `A`.
 * @param[in]  b      `B`: `op(A)`-columns by `ncols_b`.
 * @param      ncols_b The number of columns of `B` and `C`.
 * @param      ldb    The leading dimension of `B`: at least its columns in row
 *                    major, its rows in column major.
 * @param      beta   Scales `C`; 0 makes `C` write-only.
 * @param[in,out] c   `C`: `op(A)`-rows by `ncols_b`; must not overlap `B`.
 * @param      ldc    The leading dimension of `C`, by the same rule.
 * @return ::BLASIUS_SPARSE_OK, or why not: ::BLASIUS_SPARSE_INVALID_ARG for
 *         a NULL pointer, a bad dimension, or a `layout` or `op` that is not a
 *         member, ::BLASIUS_SPARSE_TYPE_MISMATCH for a matrix of another
 *         datatype, both with `C` untouched.
 */
BLASIUS_API blasius_sparse_status blasius_sparse_spmm_d(blasius_sparse_layout layout, blasius_sparse_op op, double alpha,
                                                        const blasius_sparse_mat* mat, const double* b, blasius_int64 ncols_b,
                                                        blasius_int64 ldb, double beta, double* c, blasius_int64 ldc);

/**
 * @brief Sparse matrix times dense matrix: `C = alpha * op(A) * B + beta * C`,
 *        in single precision. Otherwise blasius_sparse_spmm_d().
 * @param      layout How `B` and `C` are stored.
 * @param      op     Which form of `A` to apply.
 * @param      alpha  Scales `op(A) * B`.
 * @param[in]  mat    The matrix `A`.
 * @param[in]  b      `B`: `op(A)`-columns by `ncols_b`.
 * @param      ncols_b The number of columns of `B` and `C`.
 * @param      ldb    The leading dimension of `B`.
 * @param      beta   Scales `C`; 0 makes `C` write-only.
 * @param[in,out] c   `C`: `op(A)`-rows by `ncols_b`; must not overlap `B`.
 * @param      ldc    The leading dimension of `C`.
 * @return As blasius_sparse_spmm_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_spmm_s(blasius_sparse_layout layout, blasius_sparse_op op, float alpha,
                                                        const blasius_sparse_mat* mat, const float* b, blasius_int64 ncols_b,
                                                        blasius_int64 ldb, float beta, float* c, blasius_int64 ldc);

/**
 * @brief Sparse matrix times dense matrix: `C = alpha * op(A) * B + beta * C`,
 *        in single-precision complex. Otherwise blasius_sparse_spmm_d().
 * @param      layout How `B` and `C` are stored.
 * @param      op     Which form of `A` to apply.
 * @param[in]  alpha  Scales `op(A) * B` (a pointer to one complex value).
 * @param[in]  mat    The matrix `A`.
 * @param[in]  b      `B`: `op(A)`-columns by `ncols_b`.
 * @param      ncols_b The number of columns of `B` and `C`.
 * @param      ldb    The leading dimension of `B`.
 * @param[in]  beta   Scales `C`; 0 makes `C` write-only.
 * @param[in,out] c   `C`: `op(A)`-rows by `ncols_b`; must not overlap `B`.
 * @param      ldc    The leading dimension of `C`.
 * @return As blasius_sparse_spmm_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_spmm_c(blasius_sparse_layout layout, blasius_sparse_op op, const void* alpha,
                                                        const blasius_sparse_mat* mat, const void* b, blasius_int64 ncols_b,
                                                        blasius_int64 ldb, const void* beta, void* c, blasius_int64 ldc);

/**
 * @brief Sparse matrix times dense matrix: `C = alpha * op(A) * B + beta * C`,
 *        in double-precision complex. Otherwise blasius_sparse_spmm_d().
 * @param      layout How `B` and `C` are stored.
 * @param      op     Which form of `A` to apply.
 * @param[in]  alpha  Scales `op(A) * B` (a pointer to one complex value).
 * @param[in]  mat    The matrix `A`.
 * @param[in]  b      `B`: `op(A)`-columns by `ncols_b`.
 * @param      ncols_b The number of columns of `B` and `C`.
 * @param      ldb    The leading dimension of `B`.
 * @param[in]  beta   Scales `C`; 0 makes `C` write-only.
 * @param[in,out] c   `C`: `op(A)`-rows by `ncols_b`; must not overlap `B`.
 * @param      ldc    The leading dimension of `C`.
 * @return As blasius_sparse_spmm_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_spmm_z(blasius_sparse_layout layout, blasius_sparse_op op, const void* alpha,
                                                        const blasius_sparse_mat* mat, const void* b, blasius_int64 ncols_b,
                                                        blasius_int64 ldb, const void* beta, void* c, blasius_int64 ldc);

/**
 * @brief Triangular solve with one right-hand side: the `x` for which
 *        `op(A) * x = alpha * b`, in double precision.
 *
 * `A` must be triangular (::BLASIUS_SPARSE_KIND_TRIANGULAR). Its diagonal is
 * checked first, once after each change of the values, so a singular matrix is
 * reported the same way whichever provider the matrix is on.
 *
 * @code
 * // The L of a factorisation, whose ones on the diagonal aren't stored.
 * d.kind = BLASIUS_SPARSE_KIND_TRIANGULAR;
 * d.fill = BLASIUS_SPARSE_FILL_LOWER;
 * d.diag = BLASIUS_SPARSE_DIAG_UNIT;
 * blasius_sparse_create(&l, &d);
 * blasius_sparse_trsv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, l, b, x); // L x = b
 * @endcode
 *
 * @param      op    Which form of `A` to solve with. Any `int` that is not a
 *                   member is ::BLASIUS_SPARSE_INVALID_ARG.
 * @param      alpha Scales `b`.
 * @param[in]  mat   The triangular matrix `A`.
 * @param[in]  b     The right-hand side: as many entries as `A` has rows.
 * @param[out] x     The solution, of the same length; must not overlap `b`.
 * @return ::BLASIUS_SPARSE_OK, or why not, with `x` untouched:
 *         ::BLASIUS_SPARSE_INVALID_ARG for a NULL pointer, an `op` that is not
 *         a member or a matrix that is not triangular,
 *         ::BLASIUS_SPARSE_TYPE_MISMATCH for a matrix of another datatype,
 *         ::BLASIUS_SPARSE_SINGULAR for a zero on the diagonal, stored or not.
 */
BLASIUS_API blasius_sparse_status blasius_sparse_trsv_d(blasius_sparse_op op, double alpha, const blasius_sparse_mat* mat, const double* b,
                                                        double* x);

/**
 * @brief Triangular solve with one right-hand side: the `x` for which
 *        `op(A) * x = alpha * b`, in single precision. Otherwise
 *        blasius_sparse_trsv_d().
 * @param      op    Which form of `A` to solve with.
 * @param      alpha Scales `b`.
 * @param[in]  mat   The triangular matrix `A`.
 * @param[in]  b     The right-hand side.
 * @param[out] x     The solution; must not overlap `b`.
 * @return As blasius_sparse_trsv_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_trsv_s(blasius_sparse_op op, float alpha, const blasius_sparse_mat* mat, const float* b,
                                                        float* x);

/**
 * @brief Triangular solve with one right-hand side: the `x` for which
 *        `op(A) * x = alpha * b`, in single-precision complex. Otherwise
 *        blasius_sparse_trsv_d().
 * @param      op    Which form of `A` to solve with.
 * @param[in]  alpha Scales `b` (a pointer to one complex value).
 * @param[in]  mat   The triangular matrix `A`.
 * @param[in]  b     The right-hand side.
 * @param[out] x     The solution; must not overlap `b`.
 * @return As blasius_sparse_trsv_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_trsv_c(blasius_sparse_op op, const void* alpha, const blasius_sparse_mat* mat,
                                                        const void* b, void* x);

/**
 * @brief Triangular solve with one right-hand side: the `x` for which
 *        `op(A) * x = alpha * b`, in double-precision complex. Otherwise
 *        blasius_sparse_trsv_d().
 * @param      op    Which form of `A` to solve with.
 * @param[in]  alpha Scales `b` (a pointer to one complex value).
 * @param[in]  mat   The triangular matrix `A`.
 * @param[in]  b     The right-hand side.
 * @param[out] x     The solution; must not overlap `b`.
 * @return As blasius_sparse_trsv_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_trsv_z(blasius_sparse_op op, const void* alpha, const blasius_sparse_mat* mat,
                                                        const void* b, void* x);

/**
 * @brief Triangular solve with many right-hand sides: the dense `X` for which
 *        `op(A) * X = alpha * B`, in double precision, under the rules of
 *        blasius_sparse_trsv_d().
 * @param      layout How `B` and `X` are stored. Any `int` that is not a
 *                    member is ::BLASIUS_SPARSE_INVALID_ARG.
 * @param      op     Which form of `A` to solve with; the same rule.
 * @param      alpha  Scales `B`.
 * @param[in]  mat    The triangular matrix `A`.
 * @param[in]  b      `B`: `A`-rows by `ncols`.
 * @param      ncols  The number of columns of `B` and `X`.
 * @param      ldb    The leading dimension of `B`: at least `ncols` in row
 *                    major, its rows in column major.
 * @param[out] x      `X`: `A`-rows by `ncols`; must not overlap `B`.
 * @param      ldx    The leading dimension of `X`, by the same rule.
 * @return As blasius_sparse_trsv_d(), and ::BLASIUS_SPARSE_INVALID_ARG for a
 *         bad dimension.
 */
BLASIUS_API blasius_sparse_status blasius_sparse_trsm_d(blasius_sparse_layout layout, blasius_sparse_op op, double alpha,
                                                        const blasius_sparse_mat* mat, const double* b, blasius_int64 ncols,
                                                        blasius_int64 ldb, double* x, blasius_int64 ldx);

/**
 * @brief Triangular solve with many right-hand sides: the dense `X` for which
 *        `op(A) * X = alpha * B`, in single precision. Otherwise
 *        blasius_sparse_trsm_d().
 * @param      layout How `B` and `X` are stored.
 * @param      op     Which form of `A` to solve with.
 * @param      alpha  Scales `B`.
 * @param[in]  mat    The triangular matrix `A`.
 * @param[in]  b      `B`: `A`-rows by `ncols`.
 * @param      ncols  The number of columns of `B` and `X`.
 * @param      ldb    The leading dimension of `B`.
 * @param[out] x      `X`: `A`-rows by `ncols`; must not overlap `B`.
 * @param      ldx    The leading dimension of `X`.
 * @return As blasius_sparse_trsm_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_trsm_s(blasius_sparse_layout layout, blasius_sparse_op op, float alpha,
                                                        const blasius_sparse_mat* mat, const float* b, blasius_int64 ncols,
                                                        blasius_int64 ldb, float* x, blasius_int64 ldx);

/**
 * @brief Triangular solve with many right-hand sides: the dense `X` for which
 *        `op(A) * X = alpha * B`, in single-precision complex. Otherwise
 *        blasius_sparse_trsm_d().
 * @param      layout How `B` and `X` are stored.
 * @param      op     Which form of `A` to solve with.
 * @param[in]  alpha  Scales `B` (a pointer to one complex value).
 * @param[in]  mat    The triangular matrix `A`.
 * @param[in]  b      `B`: `A`-rows by `ncols`.
 * @param      ncols  The number of columns of `B` and `X`.
 * @param      ldb    The leading dimension of `B`.
 * @param[out] x      `X`: `A`-rows by `ncols`; must not overlap `B`.
 * @param      ldx    The leading dimension of `X`.
 * @return As blasius_sparse_trsm_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_trsm_c(blasius_sparse_layout layout, blasius_sparse_op op, const void* alpha,
                                                        const blasius_sparse_mat* mat, const void* b, blasius_int64 ncols,
                                                        blasius_int64 ldb, void* x, blasius_int64 ldx);

/**
 * @brief Triangular solve with many right-hand sides: the dense `X` for which
 *        `op(A) * X = alpha * B`, in double-precision complex. Otherwise
 *        blasius_sparse_trsm_d().
 * @param      layout How `B` and `X` are stored.
 * @param      op     Which form of `A` to solve with.
 * @param[in]  alpha  Scales `B` (a pointer to one complex value).
 * @param[in]  mat    The triangular matrix `A`.
 * @param[in]  b      `B`: `A`-rows by `ncols`.
 * @param      ncols  The number of columns of `B` and `X`.
 * @param      ldb    The leading dimension of `B`.
 * @param[out] x      `X`: `A`-rows by `ncols`; must not overlap `B`.
 * @param      ldx    The leading dimension of `X`.
 * @return As blasius_sparse_trsm_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_trsm_z(blasius_sparse_layout layout, blasius_sparse_op op, const void* alpha,
                                                        const blasius_sparse_mat* mat, const void* b, blasius_int64 ncols,
                                                        blasius_int64 ldb, void* x, blasius_int64 ldx);

/**
 * @brief Plan a conversion: `op(A)` as arrays of another format, or of the same
 *        one in order.
 *
 * The result is zero-based. The rows (CSC: columns) come in order, the entries of
 * each in ascending order, and each place once: entries with the same row and
 * column are summed. An entry is kept even when its value is zero.
 *
 * The result has `A`'s datatype, integer types and attributes, so set `kind`,
 * `fill` and `diag` as they are in `A`'s descriptor to make a matrix of it.
 * With `op` other than ::BLASIUS_SPARSE_NO_TRANS, a triangle changes sides:
 * `fill` becomes the other one. Entries that the attributes leave out (the other
 * triangle, a unit diagonal) are not in the result.
 *
 * @code
 * // The CSC arrays of a double-precision matrix with 32-bit indices.
 * blasius_sparse_plan* plan = NULL;
 * int64_t nnz = 0;
 * if (blasius_sparse_convert_plan(&plan, BLASIUS_SPARSE_NO_TRANS, a, BLASIUS_SPARSE_FORMAT_CSC, &nnz) == BLASIUS_SPARSE_OK) {
 *     int* col_ptr = malloc((cols + 1) * sizeof *col_ptr);
 *     int* row_ind = malloc(nnz * sizeof *row_ind);
 *     double* values = malloc(nnz * sizeof *values);
 *     blasius_sparse_plan_fill(plan, col_ptr, row_ind, values);
 *     blasius_sparse_plan_destroy(plan);
 * }
 * @endcode
 *
 * @param[out] plan   Receives the plan, or NULL on failure; release it with
 *                    blasius_sparse_plan_destroy().
 * @param      op     Which form of `A` to convert.
 * @param[in]  mat    The matrix `A`. It must outlive the last
 *                    blasius_sparse_plan_fill().
 * @param      format The format of the result: CSR, CSC or COO. BSR also needs a
 *                    block shape: see blasius_sparse_convert_bsr_plan().
 * @param[out] nnz    Receives the number of entries; untouched on failure.
 * @return ::BLASIUS_SPARSE_OK, or why not: ::BLASIUS_SPARSE_INVALID_ARG for a
 *         bad argument, also when the result's `indices` would count a dimension
 *         that `A`'s index type can't; ::BLASIUS_SPARSE_OVERFLOW when a BSR
 *         matrix has more entries than 32-bit offsets can count; or as every
 *         operation (see the file comment).
 */
BLASIUS_API blasius_sparse_status blasius_sparse_convert_plan(blasius_sparse_plan** plan, blasius_sparse_op op,
                                                              const blasius_sparse_mat* mat, blasius_sparse_format format,
                                                              blasius_int64* nnz);

/**
 * @brief Plan a conversion to BSR: `op(A)` in dense blocks.
 *
 * As blasius_sparse_convert_plan(), counted in blocks: the result has the blocks
 * that hold at least one entry, the block columns of each block row in ascending
 * order. A place in a block that has no entry, or whose entry `A`'s attributes
 * leave out, is zero.
 *
 * @param[out] plan         Receives the plan, or NULL on failure; release it
 *                          with blasius_sparse_plan_destroy().
 * @param      op           Which form of `A` to convert.
 * @param[in]  mat          The matrix `A`, in any format. It must outlive the
 *                          last blasius_sparse_plan_fill().
 * @param      block_rows   The rows of a block: a divisor of `op(A)`'s rows.
 * @param      block_cols   The columns of a block: a divisor of `op(A)`'s
 *                          columns.
 * @param      block_layout How each block is to be stored.
 * @param[out] nnz          Receives the number of blocks; untouched on failure.
 *                          `values` needs room for `nnz * block_rows *
 *                          block_cols` values.
 * @return As blasius_sparse_convert_plan().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_convert_bsr_plan(blasius_sparse_plan** plan, blasius_sparse_op op,
                                                                  const blasius_sparse_mat* mat, int block_rows, int block_cols,
                                                                  blasius_sparse_layout block_layout, blasius_int64* nnz);

/**
 * @brief Plan a product of two sparse matrices: `op(A) * op(B)` in CSR.
 *
 * The result is a general CSR matrix with zero-based indices, whatever `A` and
 * `B` are: a triangle is mirrored or completed as the attributes say, and a unit
 * diagonal is there. The columns of each row are in ascending order, each once.
 * It has `A`'s and `B`'s datatype and integer types.
 *
 * The structure comes from the operands' structures alone: a place is in the
 * result when some pair of entries meets there, even if the values cancel or are
 * zero. So it stays the same when values change.
 *
 * @code
 * // C = A * B, double precision with 32-bit indices.
 * blasius_sparse_plan* plan = NULL;
 * int64_t nnz = 0;
 * if (blasius_sparse_spgemm_plan(&plan, BLASIUS_SPARSE_NO_TRANS, a, BLASIUS_SPARSE_NO_TRANS, b, &nnz) == BLASIUS_SPARSE_OK) {
 *     int* row_ptr = malloc((rows_of_a + 1) * sizeof *row_ptr);
 *     int* col_ind = malloc(nnz * sizeof *col_ind);
 *     double* values = malloc(nnz * sizeof *values);
 *     blasius_sparse_plan_fill(plan, row_ptr, col_ind, values);
 *     blasius_sparse_plan_destroy(plan);
 * }
 * @endcode
 *
 * It runs on `A`'s provider, which reads `B`'s arrays as they are, also when `B`
 * is bound to another one. Where that provider lacks the product, or does not
 * take `B`, it is a Gap.
 *
 * @param[out] plan Receives the plan, or NULL on failure; release it with
 *                  blasius_sparse_plan_destroy().
 * @param      op_a Which form of `A` to multiply.
 * @param[in]  a    The matrix `A`. Both matrices must outlive the last
 *                  blasius_sparse_plan_fill().
 * @param      op_b Which form of `B` to multiply by.
 * @param[in]  b    The matrix `B`; it may be `A` itself.
 * @param[out] nnz  Receives the number of entries; untouched on failure.
 * @return ::BLASIUS_SPARSE_OK, or why not: ::BLASIUS_SPARSE_INVALID_ARG for a
 *         bad argument, also when `op(A)`'s columns are not as many as `op(B)`'s
 *         rows, or the index type can't count the result's columns;
 *         ::BLASIUS_SPARSE_TYPE_MISMATCH when `A` and `B` differ in datatype or
 *         integer types; ::BLASIUS_SPARSE_OVERFLOW when the result has more
 *         entries than 32-bit offsets can count; or as every operation (see the
 *         file comment).
 */
BLASIUS_API blasius_sparse_status blasius_sparse_spgemm_plan(blasius_sparse_plan** plan, blasius_sparse_op op_a,
                                                             const blasius_sparse_mat* a, blasius_sparse_op op_b,
                                                             const blasius_sparse_mat* b, blasius_int64* nnz);

/**
 * @brief Plan a sum of two sparse matrices: `alpha * op(A) + B` in CSR, in double
 *        precision.
 *
 * The result is as blasius_sparse_spgemm_plan()'s: general, zero-based, in order,
 * with a place for every entry of `op(A)` or `B`, also when `alpha` is zero.
 *
 * @param[out] plan  Receives the plan, or NULL on failure; release it with
 *                   blasius_sparse_plan_destroy().
 * @param      op    Which form of `A` to add.
 * @param      alpha Scales `op(A)`.
 * @param[in]  a     The matrix `A`. Both matrices must outlive the last
 *                   blasius_sparse_plan_fill().
 * @param[in]  b     The matrix `B`, of the size of `op(A)`; it may be `A` itself.
 * @param[out] nnz   Receives the number of entries; untouched on failure.
 * @return As blasius_sparse_spgemm_plan(); ::BLASIUS_SPARSE_TYPE_MISMATCH also
 *         when the matrices are not in double precision.
 */
BLASIUS_API blasius_sparse_status blasius_sparse_add_plan_d(blasius_sparse_plan** plan, blasius_sparse_op op, double alpha,
                                                            const blasius_sparse_mat* a, const blasius_sparse_mat* b, blasius_int64* nnz);

/**
 * @brief Plan a sum of two sparse matrices: `alpha * op(A) + B` in CSR, in
 *        single precision. Otherwise blasius_sparse_add_plan_d().
 * @param[out] plan  Receives the plan.
 * @param      op    Which form of `A` to add.
 * @param      alpha Scales `op(A)`.
 * @param[in]  a     The matrix `A`.
 * @param[in]  b     The matrix `B`.
 * @param[out] nnz   Receives the number of entries.
 * @return As blasius_sparse_add_plan_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_add_plan_s(blasius_sparse_plan** plan, blasius_sparse_op op, float alpha,
                                                            const blasius_sparse_mat* a, const blasius_sparse_mat* b, blasius_int64* nnz);

/**
 * @brief Plan a sum of two sparse matrices: `alpha * op(A) + B` in CSR, in
 *        single-precision complex. Otherwise blasius_sparse_add_plan_d().
 * @param[out] plan  Receives the plan.
 * @param      op    Which form of `A` to add.
 * @param[in]  alpha Scales `op(A)` (a pointer to one complex value).
 * @param[in]  a     The matrix `A`.
 * @param[in]  b     The matrix `B`.
 * @param[out] nnz   Receives the number of entries.
 * @return As blasius_sparse_add_plan_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_add_plan_c(blasius_sparse_plan** plan, blasius_sparse_op op, const void* alpha,
                                                            const blasius_sparse_mat* a, const blasius_sparse_mat* b, blasius_int64* nnz);

/**
 * @brief Plan a sum of two sparse matrices: `alpha * op(A) + B` in CSR, in
 *        double-precision complex. Otherwise blasius_sparse_add_plan_d().
 * @param[out] plan  Receives the plan.
 * @param      op    Which form of `A` to add.
 * @param[in]  alpha Scales `op(A)` (a pointer to one complex value).
 * @param[in]  a     The matrix `A`.
 * @param[in]  b     The matrix `B`.
 * @param[out] nnz   Receives the number of entries.
 * @return As blasius_sparse_add_plan_d().
 */
BLASIUS_API blasius_sparse_status blasius_sparse_add_plan_z(blasius_sparse_plan** plan, blasius_sparse_op op, const void* alpha,
                                                            const blasius_sparse_mat* a, const blasius_sparse_mat* b, blasius_int64* nnz);

/**
 * @brief Write a planned matrix into the caller's arrays.
 *
 * A plan can be filled any number of times. After blasius_sparse_values_changed()
 * on a matrix it was made from, the next fill computes the values again; the
 * structure and the number of entries stay the same.
 *
 * @param      plan    The plan.
 * @param[out] offsets The offsets, one more than there are rows (CSC: columns;
 *                     BSR: block rows); for COO the row of each entry.
 * @param[out] indices The index of each entry (BSR: block); may be NULL when
 *                     there is none.
 * @param[out] values  The value of each entry (BSR: every value of each block);
 *                     may be NULL when there is none.
 * @return ::BLASIUS_SPARSE_OK, or why not; the arrays are then untouched.
 */
BLASIUS_API blasius_sparse_status blasius_sparse_plan_fill(blasius_sparse_plan* plan, void* offsets, void* indices, void* values);

/**
 * @brief Destroy a plan; its matrices and the arrays it filled stay. The
 *        matrices may be gone already.
 * @param plan The plan.
 * @return ::BLASIUS_SPARSE_OK, or ::BLASIUS_SPARSE_INVALID_ARG for a NULL plan.
 */
BLASIUS_API blasius_sparse_status blasius_sparse_plan_destroy(blasius_sparse_plan* plan);

#endif

#endif /* BLASIUS_SPARSE_H */
