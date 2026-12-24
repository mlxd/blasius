// SPDX-License-Identifier: Apache-2.0
/**
 * @file oracle.hpp
 * @brief The provider-independent equivalence oracle shared by the Consumer stand-ins
 *        (tests/consumers).
 *
 * Everything here is plain C++: the residual and identity checks never call
 * BLAS or LAPACK, so a wrong provider cannot vouch for itself.
 *
 * Matrices are held column-major (`Mat`); `pack`/`unpack` move them to and from
 * a LAPACKE/CBLAS buffer in either layout with a padded leading dimension.
 * Tolerances scale with n * eps * ||A|| (Frobenius norms throughout).
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <type_traits>
#include <vector>

namespace oracle {

/** @brief The real type under `T`: `T` itself, or `R` for `std::complex<R>` (real_t). */
template <class T>
struct real_of {
    using type = T;
};
template <class R>
struct real_of<std::complex<R>> {
    using type = R;
};
/** @brief The real type under `T`. */
template <class T>
using real_t = typename real_of<T>::type;
/** @brief Whether `T` is a complex type. */
template <class T>
inline constexpr bool is_complex_v = !std::is_same_v<T, real_t<T>>;

/** @brief The complex conjugate of @p x; @p x itself for a real type. */
template <class T>
T conj(T x) {
    if constexpr (is_complex_v<T>) {
        return std::conj(x);
    } else {
        return x;
    }
}

/** @brief Machine epsilon of the real type under `T`. */
template <class T>
double eps() {
    return static_cast<double>(std::numeric_limits<real_t<T>>::epsilon());
}

/**
 * @brief The constant in front of n * eps * ||A||.
 *
 * LAPACK's own test suite accepts a scaled residual below 30; the stand-ins use the same bound.
 */
inline constexpr double kResidual = 30.0;

inline constexpr int kRowMajor = 101; /**< LAPACK_ROW_MAJOR, CblasRowMajor */
inline constexpr int kColMajor = 102; /**< LAPACK_COL_MAJOR, CblasColMajor */

/** @brief "row" or "col", for messages. */
inline const char* layout_name(int layout) { return layout == kRowMajor ? "row" : "col"; }

/** @brief A dense column-major matrix, the oracle's own storage whatever layout a routine is called in. */
template <class T>
struct Mat {
    int rows = 0;
    int cols = 0;
    std::vector<T> v;
    Mat() = default;
    /** @brief An r x c matrix of zeros. */
    Mat(int r, int c) : rows(r), cols(c), v(static_cast<std::size_t>(r) * static_cast<std::size_t>(c)) {}
    /** @brief Element (i, j). */
    T& operator()(int i, int j) { return v[static_cast<std::size_t>(j) * rows + i]; }
    const T& operator()(int i, int j) const { return v[static_cast<std::size_t>(j) * rows + i]; }
};

/**
 * @brief The leading dimension used for a rows x cols operand: one more than the minimum, so a
 *        provider that ignores lda gets caught.
 */
inline int ld_for(int rows, int cols, int layout) { return (layout == kColMajor ? rows : cols) + 1; }

/** @brief @p a laid out for a call in @p layout with leading dimension @p ld; the padding is filled with -777 so a read of it shows. */
template <class T>
std::vector<T> pack(const Mat<T>& a, int layout, int ld) {
    const std::size_t outer = layout == kColMajor ? a.cols : a.rows;
    std::vector<T> b(std::max<std::size_t>(outer * ld, 1), T(-777));
    for (int j = 0; j < a.cols; ++j) {
        for (int i = 0; i < a.rows; ++i) {
            const std::size_t k = layout == kColMajor ? static_cast<std::size_t>(j) * ld + i : static_cast<std::size_t>(i) * ld + j;
            b[k] = a(i, j);
        }
    }
    return b;
}

/** @brief The rows x cols matrix a routine left in @p b (the inverse of pack()). */
template <class T>
Mat<T> unpack(const std::vector<T>& b, int rows, int cols, int layout, int ld) {
    Mat<T> a(rows, cols);
    for (int j = 0; j < cols; ++j) {
        for (int i = 0; i < rows; ++i) {
            const std::size_t k = layout == kColMajor ? static_cast<std::size_t>(j) * ld + i : static_cast<std::size_t>(i) * ld + j;
            a(i, j) = b[k];
        }
    }
    return a;
}

/** @brief A fixed-seed generator: the same inputs in every layout, provider and process. */
class Rng {
  public:
    /** @brief A generator starting from @p seed. */
    explicit Rng(std::uint64_t seed) : s_(seed) {}
    /** @brief The next value, in [-1, 1) (a 64-bit LCG). */
    double next() { // in [-1, 1)
        s_ = s_ * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<double>(s_ >> 11) / static_cast<double>(1ULL << 52) - 1.0;
    }
    /** @brief The next value as a `T`: real and imaginary parts from next(). */
    template <class T>
    T scalar() {
        if constexpr (is_complex_v<T>) {
            const double re = next();
            const double im = next();
            return T(static_cast<real_t<T>>(re), static_cast<real_t<T>>(im));
        } else {
            return static_cast<T>(next());
        }
    }

  private:
    std::uint64_t s_;
};

/** @brief A rows x cols matrix of values in [-1, 1) from @p rng. */
template <class T>
Mat<T> random(int rows, int cols, Rng& rng) {
    Mat<T> a(rows, cols);
    for (auto& x : a.v) {
        x = rng.scalar<T>();
    }
    return a;
}

/** @brief The n x n identity. */
template <class T>
Mat<T> identity(int n) {
    Mat<T> a(n, n);
    for (int i = 0; i < n; ++i) {
        a(i, i) = T(1);
    }
    return a;
}

/** @brief The product a b, computed plainly as the reference. */
template <class T>
Mat<T> mul(const Mat<T>& a, const Mat<T>& b) {
    Mat<T> c(a.rows, b.cols);
    for (int j = 0; j < b.cols; ++j) {
        for (int k = 0; k < a.cols; ++k) {
            const T bkj = b(k, j);
            for (int i = 0; i < a.rows; ++i) {
                c(i, j) += a(i, k) * bkj;
            }
        }
    }
    return c;
}

/** @brief The conjugate transpose of @p a. */
template <class T>
Mat<T> adjoint(const Mat<T>& a) {
    Mat<T> c(a.cols, a.rows);
    for (int j = 0; j < a.cols; ++j) {
        for (int i = 0; i < a.rows; ++i) {
            c(j, i) = conj(a(i, j));
        }
    }
    return c;
}

/** @brief The transpose of @p a. */
template <class T>
Mat<T> transpose(const Mat<T>& a) {
    Mat<T> c(a.cols, a.rows);
    for (int j = 0; j < a.cols; ++j) {
        for (int i = 0; i < a.rows; ++i) {
            c(j, i) = a(i, j);
        }
    }
    return c;
}

/** @brief a - b. */
template <class T>
Mat<T> sub(const Mat<T>& a, const Mat<T>& b) {
    Mat<T> c = a;
    for (std::size_t k = 0; k < c.v.size(); ++k) {
        c.v[k] -= b.v[k];
    }
    return c;
}

/** @brief alpha a. */
template <class T>
Mat<T> scale(const Mat<T>& a, T alpha) {
    Mat<T> c = a;
    for (auto& x : c.v) {
        x *= alpha;
    }
    return c;
}

/** @brief The Frobenius norm of @p a, for scaled residuals. */
template <class T>
double norm(const Mat<T>& a) {
    double s = 0;
    for (const auto& x : a.v) {
        const double m = std::abs(x);
        s += m * m;
    }
    return std::sqrt(s);
}

/** @brief ||A^H A - I|| for the columns of a (orthonormal columns). */
template <class T>
double orthonormality(const Mat<T>& a) {
    return norm(sub(mul(adjoint(a), a), identity<T>(a.cols)));
}

/** @brief A random Hermitian (real symmetric) matrix. */
template <class T>
Mat<T> hermitian(int n, Rng& rng) {
    Mat<T> a = random<T>(n, n, rng);
    Mat<T> h = a;
    const Mat<T> ah = adjoint(a);
    for (std::size_t k = 0; k < h.v.size(); ++k) {
        h.v[k] = (a.v[k] + ah.v[k]) * static_cast<real_t<T>>(0.5);
    }
    for (int i = 0; i < n; ++i) {
        h(i, i) = T(std::real(h(i, i)));
    }
    return h;
}

/** @brief Invariants a run yields: values two runs must agree on within tolerance. */
struct Invariants {
    std::vector<double> values;                 /**< compared elementwise */
    std::vector<std::complex<double>> spectrum; /**< compared as a multiset */
    /** @brief Record one value. */
    void add(double x) { values.push_back(x); }
    /** @brief Record the absolute value of every element of @p a. */
    template <class T>
    void add_abs(const Mat<T>& a) {
        for (const auto& x : a.v) {
            values.push_back(std::abs(x));
        }
    }
};

/** @brief The largest absolute value in @p v (0 when empty). */
inline double max_abs(const std::vector<double>& v) {
    double m = 0;
    for (const double x : v) {
        m = std::max(m, std::abs(x));
    }
    return m;
}

/**
 * @brief Greedy nearest matching of two spectra; returns the largest distance (inf on a size
 *        mismatch).
 */
inline double spectrum_distance(std::vector<std::complex<double>> a, std::vector<std::complex<double>> b) {
    if (a.size() != b.size()) { return std::numeric_limits<double>::infinity(); }
    double worst = 0;
    for (const auto& x : a) {
        std::size_t best = 0;
        double d = std::numeric_limits<double>::infinity();
        for (std::size_t k = 0; k < b.size(); ++k) {
            if (std::abs(b[k] - x) < d) {
                d = std::abs(b[k] - x);
                best = k;
            }
        }
        worst = std::max(worst, d);
        b.erase(b.begin() + static_cast<std::ptrdiff_t>(best));
    }
    return worst;
}

/** @brief The scaled difference of two invariant sets (1.0 means exactly at tolerance). */
inline double invariants_gap(const Invariants& a, const Invariants& b, double tol) {
    if (a.values.size() != b.values.size() || a.spectrum.size() != b.spectrum.size()) { return std::numeric_limits<double>::infinity(); }
    double scale = std::max(1.0, max_abs(a.values));
    for (const auto& z : a.spectrum) {
        scale = std::max(scale, std::abs(z));
    }
    double gap = 0;
    for (std::size_t k = 0; k < a.values.size(); ++k) {
        gap = std::max(gap, std::abs(a.values[k] - b.values[k]));
    }
    gap = std::max(gap, spectrum_distance(a.spectrum, b.spectrum));
    return gap / (tol * scale);
}

/** @brief @p inv as text, for a failure message. */
inline std::string format(const Invariants& inv) {
    std::string out;
    char buf[64];
    for (const double x : inv.values) {
        std::snprintf(buf, sizeof buf, "%s%.9g", out.empty() ? "" : ",", x);
        out += buf;
    }
    std::vector<std::complex<double>> s = inv.spectrum;
    std::sort(s.begin(), s.end(), [](auto x, auto y) { return x.real() != y.real() ? x.real() < y.real() : x.imag() < y.imag(); });
    for (const auto& z : s) {
        std::snprintf(buf, sizeof buf, "%s%.9g%+.9gi", out.empty() ? "" : ",", z.real(), z.imag());
        out += buf;
    }
    return out;
}

/**
 * @brief One routine run in one layout: named checks, each a scaled residual that must stay at or
 *        below 1.
 */
class Check {
  public:
    /** @brief A check named @p name, passing until a bound or expectation fails. */
    explicit Check(std::string name) : name_(std::move(name)) {}
    /** @brief residual <= tol, reported as residual / tol. */
    void bound(const char* what, double residual, double tol) {
        const double r = residual / tol;
        if (!(r <= 1.0)) { // also catches NaN
            std::printf("  FAIL %s: %s scaled residual %.3g (residual %.3g, tolerance %.3g)\n", name_.c_str(), what, r, residual, tol);
            ok_ = false;
        }
    }
    /** @brief Fail with @p what unless @p cond holds. */
    void expect(const char* what, bool cond) {
        if (!cond) {
            std::printf("  FAIL %s: %s\n", name_.c_str(), what);
            ok_ = false;
        }
    }
    /** @brief Whether every bound and expectation held. */
    bool ok() const { return ok_; }
    /** @brief The check's name. */
    const std::string& name() const { return name_; }

  private:
    std::string name_;
    bool ok_ = true;
};

} // namespace oracle
