// SPDX-License-Identifier: Apache-2.0
/**
 * @file sparse_products.hpp
 * @brief Sparse times sparse and sparse plus sparse in plain loops, and how many entries they give.
 *
 * The reference provider computes with these. The counts are asked before any provider is, because a
 * result with more entries than 32-bit offsets can count must be a status, whatever a library does
 * with it.
 *
 * Results are general matrices: the attributes of the operands are applied. An entry of the result
 * is there because of the structure of the operands, also when its value is zero.
 */
#ifndef BLASIUS_SPARSE_SPARSE_PRODUCTS_HPP
#define BLASIUS_SPARSE_SPARSE_PRODUCTS_HPP
#include <functional>

#include "sparse_adapter.hpp"

namespace blasius::sparse {

/** @brief Show @p use op_a(@p a) * op_b(@p b), in CSR with each place once and the rows in no order. */
void multiplySparse(Op op_a, const MatrixView& a, Op op_b, const MatrixView& b, const std::function<void(const MatrixView&)>& use);

/** @brief Show @p use alpha * op(@p a) + @p b in the same form; @p alpha is of the matrices' datatype. */
void addSparse(Op op, const void* alpha, const MatrixView& a, const MatrixView& b, const std::function<void(const MatrixView&)>& use);

/**
 * @brief Whether op_a(@p a) * op_b(@p b), of LP64 matrices, has more than @p limit entries.
 *
 * It counts them only when the sizes and the lengths of the rows don't settle it, which takes about
 * as long as the product does in plain loops.
 */
[[nodiscard]] bool productExceeds(Op op_a, const MatrixView& a, Op op_b, const MatrixView& b, long long limit);

/** @brief Whether op(@p a) + @p b, of LP64 matrices, has more than @p limit entries. */
[[nodiscard]] bool sumExceeds(Op op, const MatrixView& a, const MatrixView& b, long long limit);

/**
 * @brief Whether the BSR matrix @p mat has more than @p limit entries: those its attributes read,
 *        each place once. False for every other format, whose offsets count the entries.
 */
[[nodiscard]] bool storedExceeds(const MatrixView& mat, long long limit);

} // namespace blasius::sparse

#endif // BLASIUS_SPARSE_SPARSE_PRODUCTS_HPP
