// SPDX-License-Identifier: Apache-2.0
/**
 * @file stored_entries.hpp
 * @brief The loops that know how a matrix is stored and what its entries stand for.
 *
 * forEachInLine() and forEachEntry() read the formats, and forEachTerm() applies the attributes. The
 * reference provider's operations are written over them, and so is what BLASius does with the matrices
 * that providers make.
 */
#ifndef BLASIUS_SPARSE_STORED_ENTRIES_HPP
#define BLASIUS_SPARSE_STORED_ENTRIES_HPP
#include <complex>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <type_traits>
#include <utility>
#include <vector>

#include "sparse_adapter.hpp"

namespace blasius::sparse {

/** @brief @p v, or its conjugate when @p conjugate; a real value is its own. */
template <class T>
T conjugateIf(bool conjugate, const T& v) {
    if constexpr (std::is_floating_point_v<T>) {
        return v;
    } else {
        return conjugate ? std::conj(v) : v;
    }
}

/** @brief Call @p f with the types of @p mat's values, offsets and indices, as `std::type_identity`s. */
template <class F>
decltype(auto) withTypes(const MatrixView& mat, F&& f) {
    return withValueType(mat.dtype, [&]<class T>(std::type_identity<T> value) {
        return withIndexTypes(mat, [&](auto offset, auto index) { return f(value, offset, index); });
    });
}

/** @brief Whether the attributes of @p a read the entry at row @p i and column @p j. */
inline bool isRead(const MatrixView& a, long long i, long long j) {
    if (a.kind == Kind::general) { return true; }
    return i == j ? a.diag != Diag::unit : (i > j) == (a.fill == Fill::lower);
}

/**
 * @brief Call `visit(place, value)` for every stored entry of one row of @p a (CSC: column), with its
 *        zero-based column (CSC: row). Not for COO, which has no lines.
 */
template <class T, class Offset, class Index, class F>
void forEachInLine(const MatrixView& a, long long line, F&& visit) {
    const auto* offsets = static_cast<const Offset*>(a.offsets);
    const auto* indices = static_cast<const Index*>(a.indices);
    const auto* values = static_cast<const T*>(a.values);
    const long long base = a.base;
    if (a.format != Format::bsr) {
        for (long long k = offsets[line] - base; k < offsets[line + 1] - base; ++k) {
            visit(indices[k] - base, values[k]);
        }
        return;
    }
    const long long width = a.block_cols;
    const long long size = a.block_rows * width;
    const long long row = line % a.block_rows; // in the block
    const bool by_rows = a.block_layout == Layout::row_major;
    const long long first = by_rows ? row * width : row;
    const long long step = by_rows ? 1 : a.block_rows;
    for (long long k = offsets[line / a.block_rows] - base; k < offsets[(line / a.block_rows) + 1] - base; ++k) {
        const long long col = (indices[k] - base) * width;
        for (long long c = 0; c < width; ++c) {
            visit(col + c, values[(k * size) + first + (c * step)]);
        }
    }
}

/** @brief Call `visit(row, col, value)`, zero-based, for every stored entry of @p a. */
template <class T, class Offset, class Index, class F>
void forEachEntry(const MatrixView& a, F&& visit) {
    if (a.format == Format::coo) {
        const auto* rows = static_cast<const Offset*>(a.offsets);
        const auto* cols = static_cast<const Index*>(a.indices);
        const auto* values = static_cast<const T*>(a.values);
        for (long long k = 0; k < a.nnz; ++k) {
            visit(rows[k] - a.base, cols[k] - a.base, values[k]);
        }
        return;
    }
    const bool by_cols = a.format == Format::csc;
    for (long long line = 0, lines = by_cols ? a.cols : a.rows; line < lines; ++line) {
        forEachInLine<T, Offset, Index>(a, line,
                                        [&](long long other, const T& v) { visit(by_cols ? other : line, by_cols ? line : other, v); });
    }
}

/**
 * @brief Call `visit(row, col, value)` for terms that add up to op(@p a): its entries without those
 *        its attributes leave out, the mirrored ones of a symmetric or Hermitian matrix, and a unit
 *        diagonal.
 */
template <class T, class Offset, class Index, class F>
void forEachTerm(Op op, const MatrixView& a, F&& visit) {
    const bool transpose = op != Op::no_trans;
    const bool conjugate = op == Op::conj_trans;
    const auto emit = [&](long long i, long long j, const T& v) { visit(transpose ? j : i, transpose ? i : j, conjugateIf(conjugate, v)); };
    if (a.kind == Kind::general) {
        forEachEntry<T, Offset, Index>(a, emit);
        return;
    }
    const bool mirrored = a.kind != Kind::triangular;
    forEachEntry<T, Offset, Index>(a, [&](long long i, long long j, const T& v) {
        if (!isRead(a, i, j)) { return; }
        emit(i, j, v);
        if (mirrored && i != j) { emit(j, i, conjugateIf(a.kind == Kind::hermitian, v)); }
    });
    for (long long i = 0; a.diag == Diag::unit && i < a.rows; ++i) {
        emit(i, i, T(1));
    }
}

/** @brief The CSR arrays of a matrix that BLASius made, zero-based. */
template <class T>
struct OwnedCsr {
    std::vector<std::int64_t> offsets;
    std::vector<std::int64_t> indices;
    std::vector<T> values;

    /** @brief @p like over these arrays instead of its own. */
    [[nodiscard]] MatrixView view(MatrixView like) const {
        like.offsets = offsets.data();
        like.indices = indices.data();
        like.values = values.data();
        like.nnz = static_cast<long long>(indices.size());
        like.width = config::IndexWidth::ILP64;
        like.index_width = config::IndexWidth::ILP64;
        like.format = Format::csr;
        like.base = 0;
        like.block_rows = like.block_cols = 1;
        return like;
    }
};

/**
 * @brief CSR arrays of @p rows rows with the entries that @p each hands to the function it is given,
 *        each row in that order. It is called twice, to count and to store.
 * @param rows The number of rows.
 * @param each Calls its argument as `visit(row, col, value)`, for the same entries each time.
 */
template <class T, class F>
OwnedCsr<T> gatherRows(long long rows, F&& each) {
    OwnedCsr<T> csr;
    csr.offsets.resize(static_cast<std::size_t>(rows) + 1);
    each([&](long long i, long long /*j*/, const T& /*v*/) { ++csr.offsets[i + 1]; });
    std::partial_sum(csr.offsets.begin(), csr.offsets.end(), csr.offsets.begin());
    csr.indices.resize(static_cast<std::size_t>(csr.offsets.back()));
    csr.values.resize(static_cast<std::size_t>(csr.offsets.back()));
    auto next = csr.offsets;
    each([&](long long i, long long j, const T& v) {
        const auto k = next[i]++;
        csr.indices[k] = j;
        csr.values[k] = v;
    });
    return csr;
}

/** @brief The stored entries of op(@p a) by rows, each row in the order of the arrays; the attributes are not applied. */
template <class T, class Offset, class Index>
OwnedCsr<T> storedByRows(Op op, const MatrixView& a) {
    const bool transpose = op != Op::no_trans;
    return gatherRows<T>(transpose ? a.cols : a.rows, [&](auto&& visit) {
        forEachEntry<T, Offset, Index>(a, [&](long long i, long long j, const T& v) {
            visit(transpose ? j : i, transpose ? i : j, conjugateIf(op == Op::conj_trans, v));
        });
    });
}

} // namespace blasius::sparse

#endif // BLASIUS_SPARSE_STORED_ENTRIES_HPP
