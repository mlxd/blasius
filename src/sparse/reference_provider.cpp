// SPDX-License-Identifier: Apache-2.0
/**
 * @file reference_provider.cpp
 * @brief The reference sparse provider: plain loops for every operation on every matrix a
 *        descriptor can describe, always available.
 *
 * It is the sparse Surface's Baseline provider. It needs no library, so a
 * vendor provider that is missing, or declines a matrix, falls back to it. It
 * is written for clarity and correctness, not speed.
 *
 * The loops of stored_entries.hpp know how a matrix is stored and what its entries stand for; the
 * operations here are written once, over those. Products and sums of sparse matrices are in
 * sparse_products.cpp.
 */
#include <algorithm>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <numeric>
#include <type_traits>
#include <utility>
#include <vector>

#include "sparse_adapter.hpp"
#include "sparse_products.hpp"
#include "stored_entries.hpp"

namespace blasius::sparse {

namespace {

/** @brief A dense matrix over the caller's array; a vector is one of one column. */
template <class T>
struct Dense {
    T* data;
    long long row_step; /**< from an entry to the one below it */
    long long col_step; /**< from an entry to the one to its right */

    Dense(Layout layout, T* entries, long long ld) :
        data(entries), row_step(layout == Layout::row_major ? ld : 1), col_step(layout == Layout::row_major ? 1 : ld) {}
    /** @brief The entry at row @p i of column @p j. */
    T& operator()(long long i, long long j) const { return data[(i * row_step) + (j * col_step)]; }
};

/** @brief y = alpha * op(A) * x + beta * y over the matrix's own types. */
template <class T, class Offset, class Index>
void multiplyVector(Op op, T alpha, const MatrixView& a, const T* x, T beta, T* y) {
    const long long out_rows = op == Op::no_trans ? a.rows : a.cols;
    for (long long i = 0; i < out_rows; ++i) {
        y[i] = beta == T{} ? T{} : beta * y[i];
    }
    // The usual product, whose rows of op(A) are the stored lines, adds each row up before it writes y: several times
    // faster than the general loop below.
    const bool by_rows = a.format == (op == Op::no_trans ? Format::csr : Format::csc);
    if (a.kind == Kind::general && by_rows) {
        const auto* offsets = static_cast<const Offset*>(a.offsets);
        const auto* indices = static_cast<const Index*>(a.indices);
        const auto* values = static_cast<const T*>(a.values);
        const long long base = a.base;
        for (long long i = 0; i < out_rows; ++i) {
            T sum{};
            for (long long k = offsets[i] - base; k < offsets[i + 1] - base; ++k) {
                sum += conjugateIf(op == Op::conj_trans, values[k]) * x[indices[k] - base];
            }
            y[i] += alpha * sum;
        }
        return;
    }
    forEachTerm<T, Offset, Index>(op, a, [&](long long row, long long col, const T& v) { y[row] += alpha * v * x[col]; });
}

/** @brief C = alpha * op(A) * B + beta * C with @p ncols columns, over the matrix's own types. */
template <class T, class Offset, class Index>
void multiply(Op op, T alpha, const MatrixView& a, const Dense<const T>& b, T beta, const Dense<T>& c, long long ncols) {
    const long long out_rows = op == Op::no_trans ? a.rows : a.cols;
    for (long long i = 0; i < out_rows; ++i) {
        for (long long j = 0; j < ncols; ++j) {
            c(i, j) = beta == T{} ? T{} : beta * c(i, j);
        }
    }
    forEachTerm<T, Offset, Index>(op, a, [&](long long row, long long col, const T& v) {
        const T av = alpha * v;
        for (long long j = 0; j < ncols; ++j) {
            c(row, j) += av * b(col, j);
        }
    });
}

/**
 * @brief Solve op(A) * X = alpha * B by substitution, @p ncols columns, for a triangular matrix in
 *        CSR, CSC or BSR.
 *
 * The stored lines are the rows of op(A) or its columns. By rows, x_i is what is left of b_i after
 * the unknowns already found; by columns, each x_i is taken out of the equations after it. Either way
 * a lower op(A) goes from the first unknown to the last, an upper one back.
 */
template <class T, class Offset, class Index>
void solve(Op op, T alpha, const MatrixView& a, const Dense<const T>& b, const Dense<T>& x, long long ncols) {
    const bool transpose = op != Op::no_trans;
    const bool conjugate = op == Op::conj_trans;
    const bool rows_stored = a.format != Format::csc;
    const bool by_rows = rows_stored != transpose;
    const bool stored_lower = a.fill == Fill::lower;
    const bool forward = stored_lower != transpose;
    const long long n = a.rows;

    // Calls visit(j, value) for each entry of line i off the diagonal, and returns the diagonal's sum.
    const bool others_before = stored_lower == rows_stored; // where a line's other entries lie
    const auto readLine = [&](long long i, auto&& visit) {
        T diagonal = a.diag == Diag::unit ? T(1) : T{};
        forEachInLine<T, Offset, Index>(a, i, [&](long long j, const T& v) {
            if (j == i) {
                if (a.diag != Diag::unit) { diagonal += conjugateIf(conjugate, v); }
            } else if ((j < i) == others_before) {
                visit(j, conjugateIf(conjugate, v));
            }
        });
        return diagonal;
    };

    for (long long c = 0; c < ncols; ++c) {
        for (long long i = 0; i < n; ++i) {
            x(i, c) = alpha * b(i, c);
        }
        for (long long step = 0; step < n; ++step) {
            const long long i = forward ? step : n - 1 - step;
            if (by_rows) {
                T rest = x(i, c);
                const T diagonal = readLine(i, [&](long long j, const T& v) { rest -= v * x(j, c); });
                x(i, c) = rest / diagonal;
            } else {
                x(i, c) /= readLine(i, [](long long, const T&) {});
                (void)readLine(i, [&](long long j, const T& v) { x(j, c) -= v * x(i, c); });
            }
        }
    }
}

/** @brief The reference provider: every operation at the matrix's datatype and widths; keeps no handle. */
class ReferenceProvider final : public Adapter {
  public:
    [[nodiscard]] const char* name() const override { return "reference"; }

    Status spmv(Op op, const void* alpha, const MatrixView& mat, void* handle, const void* x, const void* beta, void* y) override {
        (void)handle;
        return withTypes(
            mat, [&]<class T, class Offset, class Index>(std::type_identity<T>, std::type_identity<Offset>, std::type_identity<Index>) {
                multiplyVector<T, Offset, Index>(op, *static_cast<const T*>(alpha), mat, static_cast<const T*>(x),
                                                 *static_cast<const T*>(beta), static_cast<T*>(y));
                return Status::Ok;
            });
    }

    Status spmm(Layout layout, Op op, const void* alpha, const MatrixView& mat, void* handle, const void* b, long long ncols_b,
                long long ldb, const void* beta, void* c, long long ldc) override {
        (void)handle;
        return withTypes(
            mat, [&]<class T, class Offset, class Index>(std::type_identity<T>, std::type_identity<Offset>, std::type_identity<Index>) {
                multiply<T, Offset, Index>(op, *static_cast<const T*>(alpha), mat, Dense<const T>(layout, static_cast<const T*>(b), ldb),
                                           *static_cast<const T*>(beta), Dense<T>(layout, static_cast<T*>(c), ldc), ncols_b);
                return Status::Ok;
            });
    }

    Status trsv(Op op, const void* alpha, const MatrixView& mat, void* handle, const void* b, void* x) override {
        return trsm(Layout::row_major, op, alpha, mat, handle, b, 1, 1, x, 1);
    }

    Status trsm(Layout layout, Op op, const void* alpha, const MatrixView& mat, void* handle, const void* b, long long ncols, long long ldb,
                void* x, long long ldx) override {
        (void)handle;
        return withTypes(
            mat, [&]<class T, class Offset, class Index>(std::type_identity<T>, std::type_identity<Offset>, std::type_identity<Index>) {
                const T& scale = *static_cast<const T*>(alpha);
                const Dense<const T> rhs(layout, static_cast<const T*>(b), ldb);
                const Dense<T> solution(layout, static_cast<T*>(x), ldx);
                if (mat.format == Format::coo) { // substitution needs a row or a column at a time
                    const auto by_rows = storedByRows<T, Offset, Index>(Op::no_trans, mat);
                    solve<T, std::int64_t, std::int64_t>(op, scale, by_rows.view(mat), rhs, solution, ncols);
                } else {
                    solve<T, Offset, Index>(op, scale, mat, rhs, solution, ncols);
                }
                return Status::Ok;
            });
    }

    Status toCsr(Op op, const MatrixView& mat, void* handle, const std::function<void(const MatrixView&)>& use) override {
        (void)handle;
        return withTypes(
            mat, [&]<class T, class Offset, class Index>(std::type_identity<T>, std::type_identity<Offset>, std::type_identity<Index>) {
                auto shape = mat;
                if (op != Op::no_trans) { std::swap(shape.rows, shape.cols); }
                const auto csr = storedByRows<T, Offset, Index>(op, mat);
                use(csr.view(shape));
                return Status::Ok;
            });
    }

    Status spgemm(Op op_a, const Operand& a, Op op_b, const Operand& b, const std::function<void(const MatrixView&)>& use) override {
        multiplySparse(op_a, a.mat, op_b, b.mat, use);
        return Status::Ok;
    }

    Status add(Op op, const void* alpha, const Operand& a, const Operand& b, const std::function<void(const MatrixView&)>& use) override {
        addSparse(op, alpha, a.mat, b.mat, use);
        return Status::Ok;
    }
};

} // namespace

bool isSingular(const MatrixView& mat) {
    if (mat.diag == Diag::unit) { return false; }
    return withTypes(mat,
                     [&]<class T, class Offset, class Index>(std::type_identity<T>, std::type_identity<Offset>, std::type_identity<Index>) {
                         std::vector<T> diagonal(static_cast<std::size_t>(mat.rows)); // summed, because entries may repeat
                         forEachEntry<T, Offset, Index>(mat, [&](long long i, long long j, const T& v) {
                             if (i == j) { diagonal[i] += v; }
                         });
                         return std::ranges::find(diagonal, T{}) != diagonal.end();
                     });
}

Adapter& referenceProvider() {
    static ReferenceProvider provider;
    return provider;
}

} // namespace blasius::sparse
