// SPDX-License-Identifier: Apache-2.0
/**
 * @file conversion.hpp
 * @brief What happens to every new matrix, converted, multiplied or added, after a provider has made
 *        it: put the entries in order, keep each place once, and write them in the caller's format and
 *        types.
 *
 * Providers return the entries of a row in different orders, and some repeat an entry. A caller gets
 * one result whatever the provider: the lines and the entries in them ascending, equal places summed.
 */
#ifndef BLASIUS_SPARSE_CONVERSION_HPP
#define BLASIUS_SPARSE_CONVERSION_HPP
#include <cstddef>
#include <cstdint>
#include <vector>

#include "sparse_adapter.hpp"

namespace blasius::sparse {

/**
 * @brief A matrix by its lines, rows or columns: zero-based, each line's entries ascending, no place
 *        twice. The values are of the source's datatype. The entries of a BSR matrix are its blocks.
 */
struct Lines {
    std::vector<std::int64_t> offsets{0}; /**< one more than there are lines */
    std::vector<std::int64_t> indices;    /**< each entry's place in its line */
    std::vector<std::byte> values;        /**< each entry's value */

    /** @brief The number of entries. */
    [[nodiscard]] long long nnz() const { return offsets.back(); }
};

/**
 * @brief The operation whose CSR arrays are the arrays of op(A) in @p format: op itself, or for CSC
 *        the other orientation, because the columns of a matrix are the rows of its transpose.
 */
[[nodiscard]] Op rowsOperation(Format format, Op op);

/**
 * @brief The lines of op(A) in @p format, from a matrix that holds rowsOperation() of it.
 *
 * An entry that @p source 's attributes leave out is left out here too.
 * @param made   What the provider made: @p source 's datatype, with any format, index types and base.
 * @param format The format asked for.
 * @param op     The operation asked for.
 * @param source The matrix A.
 */
[[nodiscard]] Lines orderedLines(const MatrixView& made, Format format, Op op, const MatrixView& source);

/** @brief The shape of the blocks of a BSR matrix, and how each is stored. */
struct BlockShape {
    int rows{1};
    int cols{1};
    Layout layout{Layout::row_major};
};

/**
 * @brief The rows @p csr of a matrix of @p dtype with @p cols columns, as BSR: lines of blocks, whose
 *        places without an entry are zero.
 *
 * The blocks must divide the matrix's sizes.
 */
[[nodiscard]] Lines inBlocks(const Lines& csr, long long cols, Dtype dtype, const BlockShape& block);

/**
 * @brief Write @p lines as zero-based arrays of @p format, in @p source 's index types, which can count
 *        everything in them.
 * @param lines        The matrix.
 * @param format       CSR, CSC, COO or BSR; COO gets each entry's row, in row order.
 * @param source       The matrix the lines came from.
 * @param[out] offsets One offset per line and one more; COO: one row per entry.
 * @param[out] indices One index per entry, or per block.
 * @param[out] values  One value per entry; BSR: every value of each block.
 */
void writeLines(const Lines& lines, Format format, const MatrixView& source, void* offsets, void* indices, void* values);

} // namespace blasius::sparse

#endif // BLASIUS_SPARSE_CONVERSION_HPP
