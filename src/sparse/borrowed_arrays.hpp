// SPDX-License-Identifier: Apache-2.0
/**
 * @file borrowed_arrays.hpp
 * @brief What a vendor Adapter can do with the caller's arrays as they are: read a CSC matrix as a
 *        CSR one, and find out whether the entries are in order and whether one is repeated.
 *
 * Many libraries do more with CSR than with CSC. The CSC arrays of A are the CSR arrays of A^T, so
 * an operation on A is another one on that matrix, over the same arrays: nothing is copied. An
 * Adapter uses the view where its library has no working CSC operation of its own, before the call
 * counts as a Gap.
 */
#ifndef BLASIUS_SPARSE_BORROWED_ARRAYS_HPP
#define BLASIUS_SPARSE_BORROWED_ARRAYS_HPP
#include <optional>

#include "sparse_adapter.hpp"

namespace blasius::sparse {

/**
 * @brief The transpose of the CSC matrix @p csc as a CSR matrix over the same arrays.
 *
 * Rows and columns change places, and with them the triangle that is read.
 */
[[nodiscard]] MatrixView transposedView(const MatrixView& csc);

/**
 * @brief The operation on V = transposedView(@p csc) that is exactly @p op on the matrix itself.
 *
 * | A                    | A = V^T | A^T = V  | A^H = conj(V)                       |
 * |----------------------|---------|----------|-------------------------------------|
 * | real                 | trans   | no_trans | no_trans                            |
 * | complex Hermitian    | trans   | no_trans | trans, because A^H = A              |
 * | complex symmetric    | trans   | no_trans | conj_trans, because V^H = conj(V)   |
 * | complex, any other   | trans   | no_trans | none: no `op` conjugates and leaves the rows where they are |
 *
 * @return The operation, or nothing where there is none; the call is then a Gap.
 */
[[nodiscard]] std::optional<Op> transposedOp(const MatrixView& csc, Op op);

/** @brief alpha * op(A) + B in terms of the CSR arrays that A's and B's are, or are the transpose of. */
struct SumOverRows {
    Op op;           /**< the operation on A's */
    bool transposed; /**< whether the sum is C^T: its CSR arrays are the CSC arrays of C */
};

/**
 * @brief How to ask for alpha * @p op(@p a) + @p b, general matrices in CSR or CSC, where a library
 *        only adds CSR matrices and only transposes the first.
 *
 * With B in CSC, B^T is the matrix over its arrays, and C^T = alpha * op(A)^T + B^T.
 * @return The operation, or nothing where there is none, as for transposedOp().
 */
[[nodiscard]] std::optional<SumOverRows> sumOverRows(Op op, const MatrixView& a, const MatrixView& b);

/**
 * @brief Whether the entries are in ascending order with no place twice: those of each row (CSC:
 *        column), or for COO all of them, by rows.
 *
 * The entries of BSR are its blocks. The C API lets callers store entries in any order and repeat
 * them. Some libraries give wrong results for such a matrix without a word, so an Adapter asks this
 * and entriesRepeat() first.
 */
[[nodiscard]] bool entriesAscend(const MatrixView& mat);

/** @brief Whether two entries have the same row and column. Entries that ascend don't; else this needs memory to tell. */
[[nodiscard]] bool entriesRepeat(const MatrixView& mat);

} // namespace blasius::sparse

#endif // BLASIUS_SPARSE_BORROWED_ARRAYS_HPP
