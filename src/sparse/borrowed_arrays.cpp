// SPDX-License-Identifier: Apache-2.0
/**
 * @file borrowed_arrays.cpp
 * @brief The implementation of borrowed_arrays.hpp.
 */
#include "borrowed_arrays.hpp"

#include <algorithm>
#include <cstddef>
#include <type_traits>
#include <utility>
#include <vector>

namespace blasius::sparse {

MatrixView transposedView(const MatrixView& csc) {
    auto view = csc;
    view.format = Format::csr;
    std::swap(view.rows, view.cols);
    if (csc.fill != Fill::none) { view.fill = csc.fill == Fill::lower ? Fill::upper : Fill::lower; }
    return view;
}

std::optional<Op> transposedOp(const MatrixView& csc, Op op) {
    if (op == Op::no_trans) { return Op::trans; }
    const bool real = csc.dtype == Dtype::s || csc.dtype == Dtype::d;
    if (op == Op::trans || real) { return Op::no_trans; }
    switch (csc.kind) {
        case Kind::hermitian: return Op::trans;
        case Kind::symmetric: return Op::conj_trans;
        default: return std::nullopt;
    }
}

std::optional<SumOverRows> sumOverRows(Op op, const MatrixView& a, const MatrixView& b) {
    const bool transposed = b.format == Format::csc; // then B's arrays are the rows of B^T, and the sum is C^T
    if (a.format == b.format) { return SumOverRows{.op = op, .transposed = transposed}; }
    // One of A's arrays and B's is a transpose, so op changes sides whichever it is.
    const auto other = transposedOp(a, op);
    if (!other) { return std::nullopt; }
    return SumOverRows{.op = *other, .transposed = transposed};
}

bool entriesAscend(const MatrixView& mat) {
    return withIndexTypes(mat, [&]<class Offset, class Index>(std::type_identity<Offset>, std::type_identity<Index>) {
        const auto* offsets = static_cast<const Offset*>(mat.offsets);
        const auto* indices = static_cast<const Index*>(mat.indices);
        if (mat.format == Format::coo) {
            for (long long k = 1; k < mat.nnz; ++k) {
                if (offsets[k] < offsets[k - 1] || (offsets[k] == offsets[k - 1] && indices[k] <= indices[k - 1])) { return false; }
            }
            return true;
        }
        const long long lines = mat.format == Format::csc ? mat.cols : mat.rows / mat.block_rows;
        for (long long line = 0; line < lines; ++line) {
            for (long long k = offsets[line] - mat.base + 1; k < offsets[line + 1] - mat.base; ++k) {
                if (indices[k] <= indices[k - 1]) { return false; }
            }
        }
        return true;
    });
}

bool entriesRepeat(const MatrixView& mat) {
    if (entriesAscend(mat)) { return false; }
    return withIndexTypes(mat, [&]<class Offset, class Index>(std::type_identity<Offset>, std::type_identity<Index>) {
        const auto* offsets = static_cast<const Offset*>(mat.offsets);
        const auto* indices = static_cast<const Index*>(mat.indices);
        if (mat.format == Format::coo) {
            std::vector<std::pair<Offset, Index>> places;
            places.reserve(static_cast<std::size_t>(mat.nnz));
            for (long long k = 0; k < mat.nnz; ++k) {
                places.emplace_back(offsets[k], indices[k]);
            }
            std::ranges::sort(places);
            return std::ranges::adjacent_find(places) != places.end();
        }
        const bool csc = mat.format == Format::csc;
        const long long lines = csc ? mat.cols : mat.rows / mat.block_rows;
        std::vector<long long> last_line(static_cast<std::size_t>(csc ? mat.rows : mat.cols / mat.block_cols), -1); // that has each index
        for (long long line = 0; line < lines; ++line) {
            for (long long k = offsets[line] - mat.base; k < offsets[line + 1] - mat.base; ++k) {
                if (std::exchange(last_line[indices[k] - mat.base], line) == line) { return true; }
            }
        }
        return false;
    });
}

} // namespace blasius::sparse
