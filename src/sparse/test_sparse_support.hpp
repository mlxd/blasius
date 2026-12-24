// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_sparse_support.hpp
 * @brief What the sparse tests share: the typed C functions under one name each, generated values,
 *        and every product of a matrix beside what its dense form says it is.
 *
 * The products take any matrix type with `value_type`, `rows`, `cols` and `dense(op)`, which returns
 * op(A) as a dense row-major matrix.
 */
#ifndef BLASIUS_SPARSE_TEST_SPARSE_SUPPORT_HPP
#define BLASIUS_SPARSE_TEST_SPARSE_SUPPORT_HPP
#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "blasius/blasius.h"
#include "blasius/blasius_sparse.h"
#include "provider_config.hpp"

namespace sparse_test {

using namespace blasius;

inline constexpr auto LP64 = config::IndexWidth::LP64;
inline constexpr auto ILP64 = config::IndexWidth::ILP64;

inline constexpr std::array<blasius_sparse_op, 3> kOps{BLASIUS_SPARSE_NO_TRANS, BLASIUS_SPARSE_TRANS, BLASIUS_SPARSE_CONJ_TRANS};
inline constexpr std::array<blasius_sparse_layout, 2> kLayouts{BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_COL_MAJOR};

/** @brief The dense matrices of the products and solves: layout and columns. One column with a stride is a case of its own. */
inline constexpr std::array<std::pair<blasius_sparse_layout, std::size_t>, 4> kDense{
    {
     {BLASIUS_SPARSE_ROW_MAJOR, 3},
     {BLASIUS_SPARSE_COL_MAJOR, 3},
     {BLASIUS_SPARSE_ROW_MAJOR, 1},
     {BLASIUS_SPARSE_COL_MAJOR, 1},
     },
};

using C = std::complex<float>;
using Z = std::complex<double>;

template <class T>
inline constexpr bool is_complex = !std::is_floating_point_v<T>;

/** @brief The real type under @p T. */
template <class T>
using Real = decltype(std::abs(T{}));

/** @brief The datatype member of @p T. */
template <class T>
constexpr blasius_sparse_dtype dtypeOf() {
    if constexpr (is_complex<T>) {
        return std::is_same_v<T, C> ? BLASIUS_SPARSE_DTYPE_C : BLASIUS_SPARSE_DTYPE_Z;
    } else {
        return std::is_same_v<T, float> ? BLASIUS_SPARSE_DTYPE_S : BLASIUS_SPARSE_DTYPE_D;
    }
}

/** @brief The typed C functions of one datatype under one name each. */
inline blasius_sparse_status spmv(blasius_sparse_op op, float alpha, const blasius_sparse_mat* a, const float* x, float beta, float* y) {
    return blasius_sparse_spmv_s(op, alpha, a, x, beta, y);
}
inline blasius_sparse_status spmv(blasius_sparse_op op, double alpha, const blasius_sparse_mat* a, const double* x, double beta,
                                  double* y) {
    return blasius_sparse_spmv_d(op, alpha, a, x, beta, y);
}
inline blasius_sparse_status spmv(blasius_sparse_op op, C alpha, const blasius_sparse_mat* a, const C* x, C beta, C* y) {
    return blasius_sparse_spmv_c(op, &alpha, a, x, &beta, y);
}
inline blasius_sparse_status spmv(blasius_sparse_op op, Z alpha, const blasius_sparse_mat* a, const Z* x, Z beta, Z* y) {
    return blasius_sparse_spmv_z(op, &alpha, a, x, &beta, y);
}
inline blasius_sparse_status spmm(blasius_sparse_layout layout, blasius_sparse_op op, float alpha, const blasius_sparse_mat* a,
                                  const float* b, std::size_t n, std::size_t ldb, float beta, float* c, std::size_t ldc) {
    return blasius_sparse_spmm_s(layout, op, alpha, a, b, static_cast<blasius_int64>(n), static_cast<blasius_int64>(ldb), beta, c,
                                 static_cast<blasius_int64>(ldc));
}
inline blasius_sparse_status spmm(blasius_sparse_layout layout, blasius_sparse_op op, double alpha, const blasius_sparse_mat* a,
                                  const double* b, std::size_t n, std::size_t ldb, double beta, double* c, std::size_t ldc) {
    return blasius_sparse_spmm_d(layout, op, alpha, a, b, static_cast<blasius_int64>(n), static_cast<blasius_int64>(ldb), beta, c,
                                 static_cast<blasius_int64>(ldc));
}
inline blasius_sparse_status spmm(blasius_sparse_layout layout, blasius_sparse_op op, C alpha, const blasius_sparse_mat* a, const C* b,
                                  std::size_t n, std::size_t ldb, C beta, C* c, std::size_t ldc) {
    return blasius_sparse_spmm_c(layout, op, &alpha, a, b, static_cast<blasius_int64>(n), static_cast<blasius_int64>(ldb), &beta, c,
                                 static_cast<blasius_int64>(ldc));
}
inline blasius_sparse_status spmm(blasius_sparse_layout layout, blasius_sparse_op op, Z alpha, const blasius_sparse_mat* a, const Z* b,
                                  std::size_t n, std::size_t ldb, Z beta, Z* c, std::size_t ldc) {
    return blasius_sparse_spmm_z(layout, op, &alpha, a, b, static_cast<blasius_int64>(n), static_cast<blasius_int64>(ldb), &beta, c,
                                 static_cast<blasius_int64>(ldc));
}

inline blasius_sparse_status trsv(blasius_sparse_op op, float alpha, const blasius_sparse_mat* a, const float* b, float* x) {
    return blasius_sparse_trsv_s(op, alpha, a, b, x);
}
inline blasius_sparse_status trsv(blasius_sparse_op op, double alpha, const blasius_sparse_mat* a, const double* b, double* x) {
    return blasius_sparse_trsv_d(op, alpha, a, b, x);
}
inline blasius_sparse_status trsv(blasius_sparse_op op, C alpha, const blasius_sparse_mat* a, const C* b, C* x) {
    return blasius_sparse_trsv_c(op, &alpha, a, b, x);
}
inline blasius_sparse_status trsv(blasius_sparse_op op, Z alpha, const blasius_sparse_mat* a, const Z* b, Z* x) {
    return blasius_sparse_trsv_z(op, &alpha, a, b, x);
}
inline blasius_sparse_status trsm(blasius_sparse_layout layout, blasius_sparse_op op, float alpha, const blasius_sparse_mat* a,
                                  const float* b, std::size_t n, std::size_t ldb, float* x, std::size_t ldx) {
    return blasius_sparse_trsm_s(layout, op, alpha, a, b, static_cast<blasius_int64>(n), static_cast<blasius_int64>(ldb), x,
                                 static_cast<blasius_int64>(ldx));
}
inline blasius_sparse_status trsm(blasius_sparse_layout layout, blasius_sparse_op op, double alpha, const blasius_sparse_mat* a,
                                  const double* b, std::size_t n, std::size_t ldb, double* x, std::size_t ldx) {
    return blasius_sparse_trsm_d(layout, op, alpha, a, b, static_cast<blasius_int64>(n), static_cast<blasius_int64>(ldb), x,
                                 static_cast<blasius_int64>(ldx));
}
inline blasius_sparse_status trsm(blasius_sparse_layout layout, blasius_sparse_op op, C alpha, const blasius_sparse_mat* a, const C* b,
                                  std::size_t n, std::size_t ldb, C* x, std::size_t ldx) {
    return blasius_sparse_trsm_c(layout, op, &alpha, a, b, static_cast<blasius_int64>(n), static_cast<blasius_int64>(ldb), x,
                                 static_cast<blasius_int64>(ldx));
}
inline blasius_sparse_status trsm(blasius_sparse_layout layout, blasius_sparse_op op, Z alpha, const blasius_sparse_mat* a, const Z* b,
                                  std::size_t n, std::size_t ldb, Z* x, std::size_t ldx) {
    return blasius_sparse_trsm_z(layout, op, &alpha, a, b, static_cast<blasius_int64>(n), static_cast<blasius_int64>(ldb), x,
                                 static_cast<blasius_int64>(ldx));
}

/** @brief A small deterministic generator: the values only have to differ. */
class Numbers {
  public:
    /** @brief The next integer in [0, @p below). */
    std::size_t integer(std::size_t below) {
        state_ = ((state_ * 1103515245U) + 12345U) & 0x7fffffffU;
        return (state_ >> 8U) % below;
    }
    /** @brief The next value, its real part and any imaginary part in [-4, 4) and never zero. */
    template <class T>
    T value() {
        const auto part = [this] { return static_cast<Real<T>>(((static_cast<double>(integer(1024)) + 0.5) / 128.0) - 4.0); };
        if constexpr (is_complex<T>) {
            const auto re = part();
            return T{re, part()};
        } else {
            return part();
        }
    }

  private:
    std::uint32_t state_{20011U};
};

/** @brief @p n generated values. */
template <class T>
std::vector<T> generated(std::size_t n) {
    Numbers numbers;
    std::vector<T> v(n);
    std::ranges::generate(v, [&] { return numbers.value<T>(); });
    return v;
}

/**
 * @brief The largest difference between two vectors of one size, relative to the largest entry of
 *        @p want; infinite when a NaN is in either.
 */
template <class T>
double maxDiff(const std::vector<T>& got, const std::vector<T>& want) {
    REQUIRE(got.size() == want.size());
    double worst = 0.0;
    double largest = 1.0;
    for (std::size_t i = 0; i < got.size(); ++i) {
        const double d = std::abs(got[i] - want[i]);
        worst = std::isnan(d) ? std::numeric_limits<double>::infinity() : std::max(worst, d);
        largest = std::max<double>(largest, std::abs(want[i]));
    }
    return worst / largest;
}

/** @brief What maxDiff() may be between two correct results in @p T. */
template <class T>
inline constexpr double kTolerance = 100.0 * std::numeric_limits<Real<T>>::epsilon();

/** @brief A result with a NaN in place of what beta == 0 must not read. */
template <class T>
T unread() {
    return T(std::numeric_limits<Real<T>>::quiet_NaN());
}

/** @brief The outputs of a run of products beside what the dense oracle says they are. */
template <class T>
struct Outputs {
    std::vector<T> got;
    std::vector<T> want;

    void append(const std::vector<T>& g, const std::vector<T>& w) {
        got.insert(got.end(), g.begin(), g.end());
        want.insert(want.end(), w.begin(), w.end());
    }
    [[nodiscard]] double error() const { return maxDiff(got, want); }
};

/** @brief One call of the runs below, for an observer that looks at the matrix after it. */
struct Call {
    blasius_sparse_task task{BLASIUS_SPARSE_TASK_SPMV};
    blasius_sparse_op op{BLASIUS_SPARSE_NO_TRANS};
    blasius_sparse_layout layout{BLASIUS_SPARSE_ROW_MAJOR}; /**< of the dense matrices; no meaning for a vector */
};

/** @brief An observer that looks at nothing. */
inline constexpr auto kNoObserver = [](const Call& /*call*/) {};

/** @brief spmv with every op, at @p alpha and @p beta; @p observe is told of each call that succeeded. */
template <class M, class T = M::value_type, class Observer = decltype(kNoObserver)>
Outputs<T> spmvOutputs(const M& a, const blasius_sparse_mat* mat, T alpha, T beta, const Observer& observe = {}) {
    Outputs<T> all;
    for (const auto op : kOps) {
        const bool t = op != BLASIUS_SPARSE_NO_TRANS;
        const std::size_t m = t ? a.cols : a.rows;
        const std::size_t n = t ? a.rows : a.cols;
        const auto d = a.dense(op);
        const auto x = generated<T>(n);
        auto y = beta == T{} ? std::vector<T>(m, unread<T>()) : generated<T>(m);
        std::vector<T> want(m);
        for (std::size_t i = 0; i < m; ++i) {
            T sum{};
            for (std::size_t j = 0; j < n; ++j) {
                sum += d[(i * n) + j] * x[j];
            }
            want[i] = (alpha * sum) + (beta == T{} ? T{} : beta * y[i]);
        }
        REQUIRE(spmv(op, alpha, mat, x.data(), beta, y.data()) == BLASIUS_SPARSE_OK);
        observe(Call{.task = BLASIUS_SPARSE_TASK_SPMV, .op = op});
        all.append(y, want);
    }
    return all;
}

/**
 * @brief spmm with every layout and op, at @p alpha and @p beta.
 *
 * The leading dimensions are larger than they need be, and C's padding must keep its values.
 */
template <class M, class T = M::value_type, class Observer = decltype(kNoObserver)>
Outputs<T> spmmOutputs(const M& a, const blasius_sparse_mat* mat, T alpha, T beta, const Observer& observe = {}) {
    constexpr std::size_t pad = 2;
    Outputs<T> all;
    for (const auto& [layout, cols] : kDense) {
        const bool by_rows = layout == BLASIUS_SPARSE_ROW_MAJOR;
        for (const auto op : kOps) {
            const bool t = op != BLASIUS_SPARSE_NO_TRANS;
            const std::size_t m = t ? a.cols : a.rows;
            const std::size_t n = t ? a.rows : a.cols;
            const std::size_t ldb = (by_rows ? cols : n) + pad;
            const std::size_t ldc = (by_rows ? cols : m) + pad;
            const auto at = [by_rows](std::size_t i, std::size_t j, std::size_t ld) { return by_rows ? (i * ld) + j : i + (j * ld); };
            const auto d = a.dense(op);
            const auto b = generated<T>(by_rows ? n * ldb : cols * ldb);
            auto c = generated<T>(by_rows ? m * ldc : cols * ldc);
            auto want = c;
            for (std::size_t i = 0; i < m; ++i) {
                for (std::size_t j = 0; j < cols; ++j) {
                    T sum{};
                    for (std::size_t k = 0; k < n; ++k) {
                        sum += d[(i * n) + k] * b[at(k, j, ldb)];
                    }
                    auto& entry = want[at(i, j, ldc)];
                    entry = (alpha * sum) + (beta == T{} ? T{} : beta * entry);
                    if (beta == T{}) { c[at(i, j, ldc)] = unread<T>(); }
                }
            }
            REQUIRE(spmm(layout, op, alpha, mat, b.data(), cols, ldb, beta, c.data(), ldc) == BLASIUS_SPARSE_OK);
            observe(Call{.task = BLASIUS_SPARSE_TASK_SPMM, .op = op, .layout = layout});
            all.append(c, want);
        }
    }
    return all;
}

/** @brief @p re, with @p im as its imaginary part where @p T has one. */
template <class T>
T scalar(double re, double im) {
    if constexpr (is_complex<T>) {
        return T{static_cast<Real<T>>(re), static_cast<Real<T>>(im)};
    } else {
        (void)im;
        return static_cast<T>(re);
    }
}

/** @brief The largest error of spmv against the dense oracle, over every op, at @p alpha and @p beta. */
template <class M, class T = M::value_type>
double spmvError(const M& a, const blasius_sparse_mat* mat, double alpha, double beta) {
    return spmvOutputs(a, mat, T(static_cast<Real<T>>(alpha)), T(static_cast<Real<T>>(beta))).error();
}

/** @brief The same for spmm, over every layout and op. */
template <class M, class T = M::value_type>
double spmmError(const M& a, const blasius_sparse_mat* mat, double alpha, double beta) {
    return spmmOutputs(a, mat, T(static_cast<Real<T>>(alpha)), T(static_cast<Real<T>>(beta))).error();
}

/** @brief Every product at a few scales, complex ones in the complex datatypes. */
template <class M, class T = M::value_type, class Observer = decltype(kNoObserver)>
Outputs<T> products(const M& a, const blasius_sparse_mat* mat, const Observer& observe = {}) {
    Outputs<T> all;
    for (const auto& [alpha, beta] : {
             std::pair{T(1), T{}},
             std::pair{scalar<T>(-1.5, 0.75), scalar<T>(0.5, -0.25)},
             std::pair{scalar<T>(0.5, 2.0), T(1)},
    }) {
        const auto v = spmvOutputs(a, mat, alpha, beta, observe);
        all.append(v.got, v.want);
        const auto m = spmmOutputs(a, mat, alpha, beta, observe);
        all.append(m.got, m.want);
    }
    return all;
}

/** @brief The largest error of any product. */
template <class M, class T = M::value_type>
double productError(const M& a, const blasius_sparse_mat* mat) {
    return products(a, mat).error();
}

/**
 * @brief Every triangular solve: trsv, and trsm in both layouts, with every op.
 *
 * Each right-hand side is op(A) times a known solution, so the oracle needs no solver. The leading
 * dimensions are larger than they need be, and the solution's padding must keep its values.
 */
template <class M, class T = M::value_type, class Observer = decltype(kNoObserver)>
Outputs<T> solves(const M& a, const blasius_sparse_mat* mat, const Observer& observe = {}) {
    constexpr std::size_t pad = 2;
    const std::size_t n = a.rows;
    const T alpha = scalar<T>(-1.5, 0.5);
    Outputs<T> all;
    for (const auto op : kOps) {
        const auto d = a.dense(op);
        for (const auto& [layout, cols] : kDense) {
            const bool by_rows = layout == BLASIUS_SPARSE_ROW_MAJOR;
            const std::size_t ldb = (by_rows ? cols : n) + pad;
            const std::size_t ldx = ldb + 1;
            const auto at = [by_rows](std::size_t i, std::size_t j, std::size_t ld) { return by_rows ? (i * ld) + j : i + (j * ld); };
            const auto solution = generated<T>(n * cols);
            std::vector<T> b((by_rows ? n : cols) * ldb);
            auto x = generated<T>((by_rows ? n : cols) * ldx);
            auto want = x;
            std::vector<T> column(n);
            for (std::size_t j = 0; j < cols; ++j) {
                for (std::size_t i = 0; i < n; ++i) {
                    T sum{};
                    for (std::size_t k = 0; k < n; ++k) {
                        sum += d[(i * n) + k] * solution[(k * cols) + j];
                    }
                    b[at(i, j, ldb)] = sum;
                    if (j == 0) { column[i] = sum; }
                    want[at(i, j, ldx)] = alpha * solution[(i * cols) + j];
                    x[at(i, j, ldx)] = unread<T>();
                }
            }
            REQUIRE(trsm(layout, op, alpha, mat, b.data(), cols, ldb, x.data(), ldx) == BLASIUS_SPARSE_OK);
            observe(Call{.task = BLASIUS_SPARSE_TASK_TRSM, .op = op, .layout = layout});
            all.append(x, want);

            std::vector<T> v(n, unread<T>());
            std::vector<T> want_v(n);
            for (std::size_t i = 0; i < n; ++i) {
                want_v[i] = alpha * solution[i * cols];
            }
            REQUIRE(trsv(op, alpha, mat, column.data(), v.data()) == BLASIUS_SPARSE_OK);
            observe(Call{.task = BLASIUS_SPARSE_TASK_TRSV, .op = op});
            all.append(v, want_v);
        }
    }
    return all;
}

/** @brief The shapes the products are checked in. */
inline constexpr std::array<std::pair<std::size_t, std::size_t>, 5> kShapes{
    {{17, 9}, {9, 17}, {1, 5}, {5, 1}, {60, 40}},
};

/** @brief Every product the tests run, or every solve, as hints. */
inline std::vector<blasius_sparse_hint> everyHint(bool solve = false) {
    std::vector<blasius_sparse_hint> hints;
    for (const auto op : kOps) {
        blasius_sparse_hint h{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
        h.task = solve ? BLASIUS_SPARSE_TASK_TRSV : BLASIUS_SPARSE_TASK_SPMV;
        h.op = op;
        h.expected_calls = 100000;
        hints.push_back(h);
        h.task = solve ? BLASIUS_SPARSE_TASK_TRSM : BLASIUS_SPARSE_TASK_SPMM;
        h.ncols = 3;
        for (const auto layout : kLayouts) {
            h.layout = layout;
            hints.push_back(h);
        }
    }
    return hints;
}

/** @brief The Gap records logged while it lives, as "provider/routine/baseline". */
class GapLog {
  public:
    GapLog() { REQUIRE(blasius_set_log_sink(&GapLog::receive, this) == BLASIUS_STATUS_OK); }
    ~GapLog() { (void)blasius_set_log_sink(nullptr, nullptr); }
    GapLog(const GapLog&) = delete;
    GapLog(GapLog&&) = delete;
    GapLog& operator=(const GapLog&) = delete;
    GapLog& operator=(GapLog&&) = delete;

    [[nodiscard]] const std::vector<std::string>& records() const { return records_; }

  private:
    static void receive(void* user, const blasius_log_record* rec) {
        if (rec->event != BLASIUS_LOG_EVENT_GAP_ROUTED || rec->level != BLASIUS_LOG_WARNING) { return; }
        static_cast<GapLog*>(user)->records_.push_back(std::string{rec->provider} + "/" + rec->routine + "/" + rec->baseline);
    }
    std::vector<std::string> records_;
};

} // namespace sparse_test

#endif // BLASIUS_SPARSE_TEST_SPARSE_SUPPORT_HPP
