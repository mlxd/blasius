// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_sparse_products.hpp
 * @brief Products and sums of two generated matrices (test_sparse_stored.hpp) beside a dense oracle.
 */
#ifndef BLASIUS_SPARSE_TEST_SPARSE_PRODUCTS_HPP
#define BLASIUS_SPARSE_TEST_SPARSE_PRODUCTS_HPP
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <utility>
#include <vector>

#include "test_sparse_stored.hpp"
#include "test_sparse_support.hpp"

namespace sparse_test {

/** @brief The typed add_plan functions under one name. */
inline blasius_sparse_status addPlan(blasius_sparse_plan** plan, blasius_sparse_op op, float alpha, const blasius_sparse_mat* a,
                                     const blasius_sparse_mat* b, blasius_int64* nnz) {
    return blasius_sparse_add_plan_s(plan, op, alpha, a, b, nnz);
}
inline blasius_sparse_status addPlan(blasius_sparse_plan** plan, blasius_sparse_op op, double alpha, const blasius_sparse_mat* a,
                                     const blasius_sparse_mat* b, blasius_int64* nnz) {
    return blasius_sparse_add_plan_d(plan, op, alpha, a, b, nnz);
}
inline blasius_sparse_status addPlan(blasius_sparse_plan** plan, blasius_sparse_op op, C alpha, const blasius_sparse_mat* a,
                                     const blasius_sparse_mat* b, blasius_int64* nnz) {
    return blasius_sparse_add_plan_c(plan, op, &alpha, a, b, nnz);
}
inline blasius_sparse_status addPlan(blasius_sparse_plan** plan, blasius_sparse_op op, Z alpha, const blasius_sparse_mat* a,
                                     const blasius_sparse_mat* b, blasius_int64* nnz) {
    return blasius_sparse_add_plan_z(plan, op, &alpha, a, b, nnz);
}

/** @brief The product of two dense row-major matrices, @p rows by @p inner and @p inner by @p cols. */
template <class T>
std::vector<T> multiplied(const std::vector<T>& a, const std::vector<T>& b, std::size_t rows, std::size_t inner, std::size_t cols) {
    std::vector<T> c(rows * cols);
    for (std::size_t i = 0; i < rows; ++i) {
        for (std::size_t k = 0; k < inner; ++k) {
            for (std::size_t j = 0; j < cols; ++j) {
                if constexpr (std::is_same_v<T, char>) {
                    if (a[(i * inner) + k] != 0 && b[(k * cols) + j] != 0) { c[(i * cols) + j] = 1; }
                } else {
                    c[(i * cols) + j] += a[(i * inner) + k] * b[(k * cols) + j];
                }
            }
        }
    }
    return c;
}

/** @brief The dense form of the CSR arrays @p c, which must have an entry exactly where @p pattern says. */
template <class M, class T = M::value_type>
std::vector<T> denseCsr(const Converted<M>& c, std::size_t rows, std::size_t cols, const std::vector<char>& pattern) {
    std::vector<T> d(rows * cols);
    std::vector<char> there(rows * cols);
    forEachIndex(c, cols, [&](std::size_t i, std::size_t j, std::size_t k) {
        d[(i * cols) + j] = c.values[k];
        there[(i * cols) + j] = 1;
    });
    CHECK(there == pattern);
    return d;
}

/**
 * @brief Fill @p plan, a product or a sum of @p a and @p b, and again after the values of either change.
 * @param want    The dense result for the values as they are.
 * @param pattern Where the result has an entry.
 */
template <class M, class F, class T = M::value_type>
Outputs<T> filledTwice(blasius_sparse_plan* plan, blasius_int64 nnz, std::size_t rows, std::size_t cols,
                       std::pair<M&, blasius_sparse_mat*> a, std::pair<M&, blasius_sparse_mat*> b, const std::vector<char>& pattern,
                       const F& want) {
    Outputs<T> all;
    const auto fill = [&] { all.append(denseCsr(filled<M>(plan, nnz, rows, BLASIUS_SPARSE_FORMAT_CSR), rows, cols, pattern), want()); };
    fill();
    for (const auto& [m, mat] : {a, b}) {
        m.changeValues();
        REQUIRE(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
        fill();
    }
    return all;
}

/** @brief op(A) * op(B), filled before and after the values of either change, beside the dense oracle. */
template <class M, class T = M::value_type>
Outputs<T> spgemmOutputs(M& a, blasius_sparse_mat* mat_a, blasius_sparse_op op_a, M& b, blasius_sparse_mat* mat_b, blasius_sparse_op op_b) {
    const bool ta = op_a != BLASIUS_SPARSE_NO_TRANS;
    const bool tb = op_b != BLASIUS_SPARSE_NO_TRANS;
    const std::size_t rows = ta ? a.cols : a.rows;
    const std::size_t inner = ta ? a.rows : a.cols;
    const std::size_t cols = tb ? b.rows : b.cols;
    blasius_sparse_plan* plan = nullptr;
    blasius_int64 nnz = -1;
    REQUIRE(blasius_sparse_spgemm_plan(&plan, op_a, mat_a, op_b, mat_b, &nnz) == BLASIUS_SPARSE_OK);
    auto all =
        filledTwice<M>(plan, nnz, rows, cols, {a, mat_a}, {b, mat_b}, multiplied(a.pattern(op_a), b.pattern(op_b), rows, inner, cols),
                       [&] { return multiplied(a.dense(op_a), b.dense(op_b), rows, inner, cols); });
    REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    return all;
}

/** @brief alpha * op(A) + B, likewise. */
template <class M, class T = M::value_type>
Outputs<T> addOutputs(blasius_sparse_op op, T alpha, M& a, blasius_sparse_mat* mat_a, M& b, blasius_sparse_mat* mat_b) {
    blasius_sparse_plan* plan = nullptr;
    blasius_int64 nnz = -1;
    REQUIRE(addPlan(&plan, op, alpha, mat_a, mat_b, &nnz) == BLASIUS_SPARSE_OK);
    auto pattern = a.pattern(op);
    const auto other = b.pattern(BLASIUS_SPARSE_NO_TRANS);
    for (std::size_t k = 0; k < pattern.size(); ++k) {
        if (other[k] != 0) { pattern[k] = 1; }
    }
    auto all = filledTwice<M>(plan, nnz, b.rows, b.cols, {a, mat_a}, {b, mat_b}, pattern, [&] {
        auto d = a.dense(op);
        const auto e = b.dense(BLASIUS_SPARSE_NO_TRANS);
        for (std::size_t k = 0; k < d.size(); ++k) {
            d[k] = (alpha * d[k]) + e[k];
        }
        return d;
    });
    REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    return all;
}

/** @brief A product or a sum, for an observer that looks at the matrices after it. */
struct PairCall {
    bool adds{false};
    blasius_sparse_op op_a{BLASIUS_SPARSE_NO_TRANS};
    blasius_sparse_op op_b{BLASIUS_SPARSE_NO_TRANS}; /**< of a product */
};

/**
 * @brief Every product and sum of a matrix with the traits @p ta and one with @p tb: with every op, and
 *        with new values.
 * @param observe Told of each call, with the handles of both.
 */
template <class M, class Observer, class T = M::value_type>
Outputs<T> pairOutputs(const Traits& ta, const Traits& tb, const Observer& observe) {
    constexpr std::size_t square = 18; // a multiple of every block
    const bool general_a = ta.kind == BLASIUS_SPARSE_KIND_GENERAL;
    const bool general_b = tb.kind == BLASIUS_SPARSE_KIND_GENERAL;
    Outputs<T> all;
    const auto run = [&](const PairCall& call, M a, M b, auto outputs) {
        CAPTURE(ta.text(), tb.text(), call.adds, static_cast<int>(call.op_a), static_cast<int>(call.op_b));
        auto* mat_a = a.create();
        auto* mat_b = b.create();
        const auto got = outputs(a, mat_a, b, mat_b);
        all.append(got.got, got.want);
        observe(call, mat_a, mat_b);
        REQUIRE(blasius_sparse_destroy(mat_b) == BLASIUS_SPARSE_OK);
        REQUIRE(blasius_sparse_destroy(mat_a) == BLASIUS_SPARSE_OK);
    };
    for (const auto op_a : kOps) {
        const bool t = op_a != BLASIUS_SPARSE_NO_TRANS;
        const auto stored = [](std::size_t rows, std::size_t cols, bool transposed, const Traits& traits) {
            return M(transposed ? cols : rows, transposed ? rows : cols, 4, traits);
        };
        for (const auto op_b : kOps) {
            run({.op_a = op_a, .op_b = op_b}, stored(general_a ? 12 : square, square, t, ta),
                stored(square, general_b ? 6 : square, op_b != BLASIUS_SPARSE_NO_TRANS, tb),
                [&](M& a, auto* mat_a, M& b, auto* mat_b) { return spgemmOutputs(a, mat_a, op_a, b, mat_b, op_b); });
        }
        const std::size_t rows = general_a && general_b ? 12 : square;
        for (const T alpha : {scalar<T>(-1.5, 0.75), T{}}) {
            run({.adds = true, .op_a = op_a}, stored(rows, square, t, ta), stored(rows, square, false, tb),
                [&](M& a, auto* mat_a, M& b, auto* mat_b) { return addOutputs(op_a, alpha, a, mat_a, b, mat_b); });
        }
    }
    return all;
}

/** @brief Pairs of matrices to multiply and add: every two storages of general ones, and every one of @p all with another. */
inline std::vector<std::pair<Traits, Traits>> pairsOf(const std::vector<Traits>& all) {
    std::vector<std::pair<Traits, Traits>> pairs;
    for (const auto& a : all) {
        for (const auto& b : all) {
            if (a.kind == BLASIUS_SPARSE_KIND_GENERAL && b.kind == BLASIUS_SPARSE_KIND_GENERAL && a.ordered == b.ordered) {
                pairs.emplace_back(a, b);
            }
        }
    }
    for (std::size_t k = 0; k < all.size(); ++k) {
        pairs.emplace_back(all[k], all[((k * 7) + 3) % all.size()]);
    }
    return pairs;
}

} // namespace sparse_test

#endif // BLASIUS_SPARSE_TEST_SPARSE_PRODUCTS_HPP
