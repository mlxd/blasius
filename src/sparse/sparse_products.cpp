// SPDX-License-Identifier: Apache-2.0
/**
 * @file sparse_products.cpp
 * @brief The implementation of sparse_products.hpp.
 */
#include "sparse_products.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vector>

#include "borrowed_arrays.hpp"
#include "stored_entries.hpp"

namespace blasius::sparse {

namespace {

/** @brief op(A) with its attributes applied, a row at a time: from A's own arrays where they hold it by rows. */
template <class T>
class Rows {
  public:
    Rows(Op op, const MatrixView& a) : view_(a) {
        if (a.kind == Kind::general) {
            if ((a.format == Format::csr || a.format == Format::bsr) && op == Op::no_trans) { return; }
            if (a.format == Format::csc && transposedOp(a, op) == Op::no_trans) {
                view_ = transposedView(a);
                return;
            }
        }
        if (op != Op::no_trans) { std::swap(view_.rows, view_.cols); }
        view_.kind = Kind::general;
        view_.fill = Fill::none;
        view_.diag = Diag::non_unit;
        own_ = withIndexTypes(a, [&]<class Offset, class Index>(std::type_identity<Offset>, std::type_identity<Index>) {
            return gatherRows<T>(view_.rows, [&](auto&& visit) { forEachTerm<T, Offset, Index>(op, a, visit); });
        });
        view_ = own_.view(view_);
    }

    [[nodiscard]] long long rows() const { return view_.rows; }
    [[nodiscard]] long long cols() const { return view_.cols; }
    /** @brief These sizes and this datatype, for a result to fill in. */
    [[nodiscard]] const MatrixView& view() const { return view_; }

    /** @brief Call `visit(col, value)` for every term of @p row; a place may come more than once. */
    template <class F>
    void forEach(long long row, F&& visit) const {
        withIndexTypes(view_, [&]<class Offset, class Index>(std::type_identity<Offset>, std::type_identity<Index>) {
            forEachInLine<T, Offset, Index>(view_, row, visit);
        });
    }

  private:
    MatrixView view_;
    OwnedCsr<T> own_;
};

/**
 * @brief The sums of the terms of each row.
 * @param rows  The number of rows.
 * @param cols  The number of columns.
 * @param terms `terms(row, add)` calls `add(col, value)` for each term of the row.
 */
template <class T, class F>
OwnedCsr<T> sumRows(long long rows, long long cols, F&& terms) {
    OwnedCsr<T> out;
    out.offsets.assign(1, 0);
    std::vector<std::int64_t> entry_of(static_cast<std::size_t>(cols), -1); // the last entry made for each column
    for (long long i = 0; i < rows; ++i) {
        const std::int64_t first = out.offsets.back();
        terms(i, [&](long long j, const T& v) {
            if (entry_of[j] >= first) {
                out.values[entry_of[j]] += v;
            } else {
                entry_of[j] = static_cast<std::int64_t>(out.indices.size());
                out.indices.push_back(j);
                out.values.push_back(v);
            }
        });
        out.offsets.push_back(static_cast<std::int64_t>(out.indices.size()));
    }
    return out;
}

/** @brief How many different columns the terms of each row of a matrix have. */
class ColumnCounter {
  public:
    explicit ColumnCounter(long long cols) : last_row_(static_cast<std::size_t>(cols), -1) {}

    /** @brief The number for @p row, whose terms `terms(add)` gives as `add(col, value)`. Each row is asked once. */
    template <class F>
    long long operator()(long long row, F&& terms) {
        long long count = 0;
        terms([&](long long j, const auto& /*value*/) { count += std::exchange(last_row_[j], row) != row ? 1 : 0; });
        return count;
    }

  private:
    std::vector<long long> last_row_; /**< that had a term in each column */
};

/** @brief The number of entries that the arrays of @p a hold. */
long long entriesOf(const MatrixView& a) { return a.nnz * a.block_rows * a.block_cols; }

/** @brief No fewer terms than op(@p a) has. */
long long termsAtMost(const MatrixView& a) {
    const bool mirrored = a.kind == Kind::symmetric || a.kind == Kind::hermitian;
    return (entriesOf(a) * (mirrored ? 2 : 1)) + (a.diag == Diag::unit ? a.rows : 0);
}

/** @brief How many terms op(@p a) has in each of its columns, or in each row. */
std::vector<long long> termsPerLine(Op op, const MatrixView& a, bool of_columns) {
    const bool counts_cols = of_columns == (op == Op::no_trans);
    std::vector<long long> terms(static_cast<std::size_t>(counts_cols ? a.cols : a.rows));
    withTypes(a, [&]<class T, class Offset, class Index>(std::type_identity<T>, std::type_identity<Offset>, std::type_identity<Index>) {
        forEachTerm<T, Offset, Index>(Op::no_trans, a, [&](long long i, long long j, const T&) { ++terms[counts_cols ? j : i]; });
    });
    return terms;
}

} // namespace

void multiplySparse(Op op_a, const MatrixView& a, Op op_b, const MatrixView& b, const std::function<void(const MatrixView&)>& use) {
    withValueType(a.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
        const Rows<T> left(op_a, a);
        const Rows<T> right(op_b, b);
        const auto product = sumRows<T>(left.rows(), right.cols(), [&](long long i, auto&& add) {
            left.forEach(i, [&](long long k, const T& u) { right.forEach(k, [&](long long j, const T& v) { add(j, u * v); }); });
        });
        auto shape = left.view();
        shape.cols = right.cols();
        use(product.view(shape));
    });
}

void addSparse(Op op, const void* alpha, const MatrixView& a, const MatrixView& b, const std::function<void(const MatrixView&)>& use) {
    withValueType(a.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
        const T scale = *static_cast<const T*>(alpha);
        const Rows<T> left(op, a);
        const Rows<T> right(Op::no_trans, b);
        const auto sum = sumRows<T>(left.rows(), left.cols(), [&](long long i, auto&& add) {
            left.forEach(i, [&](long long j, const T& v) { add(j, scale * v); });
            right.forEach(i, add);
        });
        use(sum.view(left.view()));
    });
}

bool productExceeds(Op op_a, const MatrixView& a, Op op_b, const MatrixView& b, long long limit) {
    const long long rows = op_a == Op::no_trans ? a.rows : a.cols;
    const long long cols = op_b == Op::no_trans ? b.cols : b.rows;
    if (rows * cols <= limit) { return false; }
    // Without places that coincide, column k of op(A) and row k of op(B) give the product of their lengths.
    const auto left_terms = termsPerLine(op_a, a, true);
    const auto right_terms = termsPerLine(op_b, b, false);
    double at_most = 0.0; // the sum may be beyond any integer
    for (std::size_t k = 0; k < left_terms.size(); ++k) {
        at_most += static_cast<double>(left_terms[k]) * static_cast<double>(right_terms[k]);
    }
    if (at_most <= static_cast<double>(limit)) { return false; }

    return withValueType(a.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
        const Rows<T> left(op_a, a);
        const Rows<T> right(op_b, b);
        std::vector<long long> right_length(static_cast<std::size_t>(right.rows()));
        ColumnCounter in_right(cols);
        for (long long k = 0; k < right.rows(); ++k) {
            right_length[k] = in_right(k, [&](auto&& add) { right.forEach(k, add); });
        }
        ColumnCounter in_product(cols);
        long long total = 0;
        for (long long i = 0; i < rows && total <= limit; ++i) {
            long long terms = 0;
            long long last = 0;
            left.forEach(i, [&](long long k, const T&) {
                ++terms;
                last = k;
            });
            if (terms == 1) { // a multiple of one row
                total += right_length[last];
            } else {
                total += in_product(i, [&](auto&& add) { left.forEach(i, [&](long long k, const T&) { right.forEach(k, add); }); });
            }
        }
        return total > limit;
    });
}

bool sumExceeds(Op op, const MatrixView& a, const MatrixView& b, long long limit) {
    if (termsAtMost(a) + termsAtMost(b) <= limit) { return false; }
    // The sum has every entry of either. That spares a huge BSR matrix the copy below.
    for (const auto* m : {&a, &b}) {
        if (storedExceeds(*m, limit)) { return true; }
    }
    return withValueType(a.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
        const Rows<T> left(op, a);
        const Rows<T> right(Op::no_trans, b);
        ColumnCounter in_sum(left.cols());
        long long total = 0;
        for (long long i = 0; i < left.rows() && total <= limit; ++i) {
            total += in_sum(i, [&](auto&& add) {
                left.forEach(i, add);
                right.forEach(i, add);
            });
        }
        return total > limit;
    });
}

bool storedExceeds(const MatrixView& mat, long long limit) {
    if (mat.format != Format::bsr || entriesOf(mat) <= limit) { return false; }
    // By blocks, and without reading a value.
    return withIndexTypes(mat, [&]<class Offset, class Index>(std::type_identity<Offset>, std::type_identity<Index>) {
        const auto* offsets = static_cast<const Offset*>(mat.offsets);
        const auto* indices = static_cast<const Index*>(mat.indices);
        const long long block_rows = mat.block_rows;
        const long long block_cols = mat.block_cols;
        const auto readIn = [&](long long row, long long col) {
            if (mat.kind == Kind::general) { return block_rows * block_cols; }
            long long read = 0;
            for (long long i = row * block_rows; i < (row + 1) * block_rows; ++i) {
                for (long long j = col * block_cols; j < (col + 1) * block_cols; ++j) {
                    read += isRead(mat, i, j) ? 1 : 0;
                }
            }
            return read;
        };
        std::vector<long long> last_row(static_cast<std::size_t>(mat.cols / block_cols), -1);
        long long total = 0;
        for (long long row = 0; row < mat.rows / block_rows; ++row) {
            for (long long k = offsets[row] - mat.base; k < offsets[row + 1] - mat.base; ++k) {
                const long long col = indices[k] - mat.base;
                if (std::exchange(last_row[col], row) != row) { total += readIn(row, col); }
            }
        }
        return total > limit;
    });
}

} // namespace blasius::sparse
