// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_accelerate_fortran_names.cpp
 * @brief macOS only: the Fortran entry points on Apple Accelerate, at both index widths.
 *
 * Accelerate spells its Fortran names `dgemm$NEWLAPACK` and `dgemm$NEWLAPACK$ILP64` and takes no
 * hidden CHARACTER lengths, so every call here passes them, as gfortran and Flang do, and checks that
 * they do no harm. Results are compared with the CBLAS or LAPACKE routine or with a known answer.
 *
 * The Baseline provider is a fixture whose results can be told from Accelerate's
 * (test_fortran_names_provider.c). test_shipped_baseline.cpp has the cases with the Shipped baseline.
 * The process-wide table keeps filled entries, so ctest runs every case in its own process.
 */
#include <algorithm>
#include <array>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "blasius/blasius_runtime.h"
#include "blasius/blasius_types.h"
#include "dispatch_table.hpp"
#include "stub_dispatch.hpp"
#include "test_presets.hpp"

using namespace blasius;
namespace cfg = blasius::config;

#ifndef FORTRAN_PROVIDER_2
#error "FORTRAN_PROVIDER_2 must name the fixture library"
#endif

extern "C" {
// Every entry point, without its signature: fortran() below gives it one.
#define BL_FORTRAN(result, name) \
    void blasius_##name##_();    \
    void blasius_##name##_64_();
#include "blasius/fortran_functions.inc"
#undef BL_FORTRAN
}

namespace {

/** @brief One routine's two entry points, in the order of FortranRoutine. */
struct Entry {
    std::string_view name;
    void (*lp64)();
    void (*ilp64)();
};
constexpr auto kEntries = std::to_array<Entry>({
#define BL_FORTRAN(result, routine) {.name = #routine, .lp64 = &blasius_##routine##_, .ilp64 = &blasius_##routine##_64_},
#include "blasius/fortran_functions.inc"
#undef BL_FORTRAN
});

/** @brief Those Accelerate does not have on macOS 15; a later one may. */
constexpr auto kAbsent = std::to_array<std::string_view>({
    "cgemmtr", "clarf1f", "clarf1l", "dcabs1",  "dgemmtr", "dlarf1f",        "dlarf1l",      "droundup_lwork", "dsecnd",  "lsame",
    "scabs1",  "second",  "sgemmtr", "slarf1f", "slarf1l", "sroundup_lwork", "xerbla_array", "zgemmtr",        "zlarf1f", "zlarf1l",
});

/** @brief The index width whose INTEGER is `Int`. */
template <class Int>
constexpr auto kWidth = sizeof(Int) == sizeof(std::int64_t) ? cfg::IndexWidth::ILP64 : cfg::IndexWidth::LP64;

/** @brief The entry point for `name` whose INTEGER is `Int`, called as `Sig`. */
template <class Sig, class Int>
Sig* fortran(std::string_view name) {
    const auto* const entry = std::ranges::find(kEntries, name, &Entry::name);
    REQUIRE(entry != kEntries.end());
    return reinterpret_cast<Sig*>(kWidth<Int> == cfg::IndexWidth::ILP64 ? entry->ilp64 : entry->lp64);
}

/** @brief What dispatch calls for the C routine `name` at the same width. */
template <class Sig, class Int>
Sig* c(const std::string& name) {
    void (*fn)() = nullptr;
    REQUIRE(blasius_lookup(name.c_str(), kWidth<Int> == cfg::IndexWidth::ILP64 ? BLASIUS_WIDTH_ILP64 : BLASIUS_WIDTH_LP64, &fn) ==
            BLASIUS_STATUS_OK);
    return reinterpret_cast<Sig*>(fn);
}

/** @brief Accelerate's own symbol for Fortran routine `name` at `width`; null when it has none. */
void* accelerateSymbol(std::string_view name, cfg::IndexWidth width) {
    const bool ilp64 = width == cfg::IndexWidth::ILP64;
    const std::string symbol = std::string{name} + (ilp64 ? "$NEWLAPACK$ILP64" : "$NEWLAPACK");
    void (*fn)() = nullptr;
    const auto status = blasius_lookup_raw(symbol.c_str(), ilp64 ? BLASIUS_WIDTH_ILP64 : BLASIUS_WIDTH_LP64, &fn);
    CHECK((status == BLASIUS_STATUS_OK) == (fn != nullptr));
    return reinterpret_cast<void*>(fn);
}

cfg::ProviderConfig fixture(cfg::IndexWidth width) {
    return {.lib_path = FORTRAN_PROVIDER_2, .prefix = "fxn_", .suffix = width == cfg::IndexWidth::ILP64 ? "64_" : "", .index_width = width};
}
std::vector<cfg::ProviderConfig> fixtureAsBaseline(cfg::IndexWidth width) { return {fixture(width)}; }

/** @brief Accelerate Active at `width`, with the fixture as the Baseline provider. */
DispatchTable& useAccelerate(cfg::IndexWidth width) {
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&fixtureAsBaseline);
    table.setOnMissing(OnMissing::Baseline);
    REQUIRE(table.swap(test::presetConfig("accelerate", width)).has_value());
    return table;
}

template <class T>
struct RealOf {
    using type = T;
};
template <class R>
struct RealOf<std::complex<R>> {
    using type = R;
};
template <class T>
using Real = RealOf<T>::type;
template <class T>
constexpr bool kComplex = !std::is_same_v<T, Real<T>>;
/** @brief 0 to 3 for s, d, c and z. */
template <class T>
constexpr std::size_t kType = (kComplex<T> ? 2 : 0) + (sizeof(Real<T>) == sizeof(double) ? 1 : 0);

/** @brief The routine's name for elements of type `T`: `dgemm` for "gemm". */
template <class T>
std::string named(std::string_view base) {
    return std::string{"sdcz"[kType<T>]} + std::string{base};
}

/** @brief Where element (i, j) of a column-major array with `rows` rows is; with i = 0, the size of its first j columns. */
template <class Int>
constexpr std::size_t at(Int i, Int j, Int rows) {
    return static_cast<std::size_t>(i) + (static_cast<std::size_t>(j) * static_cast<std::size_t>(rows));
}

/** @brief `n` small numbers in no order, the same on every call. */
template <class T>
std::vector<T> numbers(std::size_t n, unsigned seed) {
    std::vector<T> v(n);
    const auto next = [&seed] {
        return static_cast<Real<T>>(static_cast<int>((seed = (seed * 1103515245U) + 12345U) >> 16U & 63U) - 31) / 8;
    };
    for (auto& x : v) {
        if constexpr (kComplex<T>) {
            const auto re = next();
            x = {re, next()};
        } else {
            x = next();
        }
    }
    return v;
}

/** @brief The largest difference between two results is rounding, for numbers of about `scale`. */
template <class V>
void checkClose(const V& got, const V& want, double scale) {
    using R = Real<typename V::value_type>;
    REQUIRE(got.size() == want.size());
    double worst = 0;
    for (std::size_t i = 0; i < got.size(); ++i) {
        worst = std::max(worst, static_cast<double>(std::abs(got[i] - want[i])));
    }
    CHECK(worst <= 200 * scale * static_cast<double>(std::numeric_limits<R>::epsilon()));
}

/** @brief ?GEMM: 13 arguments, 7 of them on the stack, then two hidden lengths. */
template <class T, class Int>
void checkGemm() {
    INFO(named<T>("gemm"));
    const Int m = 5;
    const Int n = 4;
    const Int k = 3;
    const T alpha{Real<T>(1.5)};
    const T beta{Real<T>(-0.5)};
    const auto a = numbers<T>(at<Int>(0, m, k), 1);
    const auto b = numbers<T>(at<Int>(0, n, k), 2);
    auto got = numbers<T>(at<Int>(0, n, m), 3);
    auto want = got;
    const char trans = kComplex<T> ? 'C' : 'T';
    using Gemm = void(const char*, const char*, const Int*, const Int*, const Int*, const T*, const T*, const Int*, const T*, const Int*,
                      const T*, T*, const Int*, std::size_t, std::size_t);
    fortran<Gemm, Int>(named<T>("gemm"))(&trans, "N", &m, &n, &k, &alpha, a.data(), &k, b.data(), &k, &beta, got.data(), &m, 1, 1);

    constexpr int kColMajor = 102;
    constexpr int kNoTrans = 111;
    constexpr int kTrans = kComplex<T> ? 113 : 112;
    if constexpr (kComplex<T>) {
        using Cblas = void(int, int, int, Int, Int, Int, const void*, const void*, Int, const void*, Int, const void*, void*, Int);
        c<Cblas, Int>("cblas_" + named<T>("gemm"))(kColMajor, kTrans, kNoTrans, m, n, k, &alpha, a.data(), k, b.data(), k, &beta,
                                                   want.data(), m);
    } else {
        using Cblas = void(int, int, int, Int, Int, Int, T, const T*, Int, const T*, Int, T, T*, Int);
        c<Cblas, Int>("cblas_" + named<T>("gemm"))(kColMajor, kTrans, kNoTrans, m, n, k, alpha, a.data(), k, b.data(), k, beta, want.data(),
                                                   m);
    }
    checkClose(got, want, 64);
}

/** @brief ?GESV against LAPACKE, and against the right-hand side it started from. */
template <class T, class Int>
void checkSolve() {
    INFO(named<T>("gesv"));
    const Int n = 6;
    const Int nrhs = 2;
    auto a = numbers<T>(at<Int>(0, n, n), 4);
    for (Int i = 0; i < n; ++i) {
        a[at(i, i, n)] += T{Real<T>(40)}; // diagonally dominant
    }
    const auto b = numbers<T>(at<Int>(0, nrhs, n), 5);
    auto lu = a;
    auto x = b;
    std::vector<Int> pivots(static_cast<std::size_t>(n));
    Int info = -99;
    using Gesv = void(const Int*, const Int*, T*, const Int*, Int*, T*, const Int*, Int*);
    fortran<Gesv, Int>(named<T>("gesv"))(&n, &nrhs, lu.data(), &n, pivots.data(), x.data(), &n, &info);
    REQUIRE(info == 0);

    auto lapacke_lu = a;
    auto lapacke_x = b;
    std::vector<Int> lapacke_pivots(static_cast<std::size_t>(n));
    using Lapacke = Int(int, Int, Int, T*, Int, Int*, T*, Int);
    REQUIRE(c<Lapacke, Int>("LAPACKE_" + named<T>("gesv"))(102, n, nrhs, lapacke_lu.data(), n, lapacke_pivots.data(), lapacke_x.data(),
                                                           n) == 0);
    CHECK(pivots == lapacke_pivots);
    checkClose(lu, lapacke_lu, 64);
    checkClose(x, lapacke_x, 1);

    std::vector<T> product(b.size());
    for (Int j = 0; j < nrhs; ++j) {
        for (Int l = 0; l < n; ++l) {
            for (Int i = 0; i < n; ++i) {
                product[at(i, j, n)] += a[at(i, l, n)] * x[at(l, j, n)];
            }
        }
    }
    checkClose(product, b, 64);

    // A matrix of zeros has no first pivot: INFO says so.
    std::ranges::fill(lu, T{});
    fortran<Gesv, Int>(named<T>("gesv"))(&n, &nrhs, lu.data(), &n, pivots.data(), x.data(), &n, &info);
    CHECK(info == 1);
}

/** @brief ?GESVD, whose workspace, INFO and two hidden lengths are on the stack, against LAPACKE. */
template <class T, class Int>
void checkSvd() {
    INFO(named<T>("gesvd"));
    using R = Real<T>;
    const Int m = 6;
    const Int n = 4;
    const auto a = numbers<T>(at<Int>(0, n, m), 6);
    const auto call = [&](T* matrix, R* s, T* u, T* vt, T* work, Int lwork) {
        Int info = -99;
        std::vector<R> rwork(at<Int>(0, n, 5));
        if constexpr (kComplex<T>) {
            using Gesvd = void(const char*, const char*, const Int*, const Int*, T*, const Int*, R*, T*, const Int*, T*, const Int*, T*,
                               const Int*, R*, Int*, std::size_t, std::size_t);
            fortran<Gesvd, Int>(named<T>("gesvd"))("S", "S", &m, &n, matrix, &m, s, u, &m, vt, &n, work, &lwork, rwork.data(), &info, 1, 1);
        } else {
            using Gesvd = void(const char*, const char*, const Int*, const Int*, T*, const Int*, R*, T*, const Int*, T*, const Int*, T*,
                               const Int*, Int*, std::size_t, std::size_t);
            fortran<Gesvd, Int>(named<T>("gesvd"))("S", "S", &m, &n, matrix, &m, s, u, &m, vt, &n, work, &lwork, &info, 1, 1);
        }
        return info;
    };
    auto matrix = a;
    std::vector<R> s(static_cast<std::size_t>(n));
    std::vector<T> u(at<Int>(0, n, m));
    std::vector<T> vt(at<Int>(0, n, n));
    T size{};
    REQUIRE(call(matrix.data(), s.data(), u.data(), vt.data(), &size, -1) == 0);
    const auto lwork = static_cast<Int>(std::real(size));
    REQUIRE(lwork >= 3 * n);
    std::vector<T> work(static_cast<std::size_t>(lwork));
    REQUIRE(call(matrix.data(), s.data(), u.data(), vt.data(), work.data(), lwork) == 0);

    auto lapacke_matrix = a;
    std::vector<R> want(s.size());
    std::vector<T> lapacke_u(u.size());
    std::vector<T> lapacke_vt(vt.size());
    std::vector<R> superb(static_cast<std::size_t>(n));
    using Lapacke = Int(int, char, char, Int, Int, T*, Int, R*, T*, Int, T*, Int, R*);
    REQUIRE(c<Lapacke, Int>("LAPACKE_" + named<T>("gesvd"))(102, 'S', 'S', m, n, lapacke_matrix.data(), m, want.data(), lapacke_u.data(), m,
                                                            lapacke_vt.data(), n, superb.data()) == 0);
    checkClose(s, want, 16);
    CHECK(s.front() > s.back());

    std::vector<T> product(a.size()); // U S VT is the matrix again
    for (Int j = 0; j < n; ++j) {
        for (Int l = 0; l < n; ++l) {
            for (Int i = 0; i < m; ++i) {
                product[at(i, j, m)] += u[at(i, l, m)] * s[static_cast<std::size_t>(l)] * vt[at(l, j, n)];
            }
        }
    }
    checkClose(product, a, 16);
}

/** @brief The functions with a REAL or DOUBLE PRECISION result: norms by reference and by CHARACTER argument. */
template <class T, class Int>
void checkRealResults() {
    using R = Real<T>;
    const std::string letters = std::to_array<const char*>({"s", "d", "sc", "dz"})[kType<T>];
    INFO(letters);
    const Int one = 1;
    const Int two = 2;
    const std::array<T, 2> x{T{R(3)}, T{R(-4)}};
    using Norm = R(const Int*, const T*, const Int*);
    CHECK(fortran<Norm, Int>(letters + "nrm2")(&two, x.data(), &one) == R(5));
    CHECK(fortran<Norm, Int>(letters + "asum")(&two, x.data(), &one) == R(7));

    // [1 -3; -2 4]: the largest column sum, row sum and element.
    const std::array<T, 4> a{T{R(1)}, T{R(-2)}, T{R(-3)}, T{R(4)}};
    std::array<R, 2> work{};
    using Lange = R(const char*, const Int*, const Int*, const T*, const Int*, R*, std::size_t);
    auto* lange = fortran<Lange, Int>(named<T>("lange"));
    CHECK(lange("1", &two, &two, a.data(), &two, work.data(), 1) == R(7));
    CHECK(lange("I", &two, &two, a.data(), &two, work.data(), 1) == R(6));
    CHECK(lange("M", &two, &two, a.data(), &two, work.data(), 1) == R(4));

    if constexpr (!kComplex<T>) {
        using Dot = R(const Int*, const T*, const Int*, const T*, const Int*);
        CHECK(fortran<Dot, Int>(named<T>("dot"))(&two, x.data(), &one, x.data(), &one) == R(25));
        using Lamch = R(const char*, std::size_t);
        CHECK(fortran<Lamch, Int>(named<T>("lamch"))("P", 1) == std::numeric_limits<R>::epsilon());
    }
}

/** @brief The six functions with a COMPLEX result, against known answers. */
template <class R, class Int>
void checkComplexResults() {
    using T = std::complex<R>;
    using Result = std::conditional_t<sizeof(R) == 4, blasius_complex_float, blasius_complex_double>; // in registers
    const auto value = [](Result z) { return T{z.real, z.imag}; };
    const Int one = 1;
    const Int two = 2;
    // conj(1+2i)(5+6i) + conj(3+4i)(7+8i) = 70 - 8i; unconjugated, -18 + 68i.
    const std::array<T, 2> x{
        {{1, 2}, {3, 4}},
    };
    const std::array<T, 2> y{
        {{5, 6}, {7, 8}},
    };
    using Dot = Result(const Int*, const T*, const Int*, const T*, const Int*);
    CHECK(value(fortran<Dot, Int>(named<T>("dotc"))(&two, x.data(), &one, y.data(), &one)) == T{70, -8});
    CHECK(value(fortran<Dot, Int>(named<T>("dotu"))(&two, x.data(), &one, y.data(), &one)) == T{-18, 68});
    const T p{10, 5};
    const T q{3, 4}; // (10+5i)/(3+4i) = 2 - i
    using Ladiv = Result(const T*, const T*);
    CHECK(std::abs(value(fortran<Ladiv, Int>(named<T>("ladiv"))(&p, &q)) - T{2, -1}) <= 4 * std::numeric_limits<R>::epsilon());
}

/** @brief Captures what BLASius logs (std::cerr) for one scope. */
class LogCapture {
  public:
    LogCapture() : old_(std::cerr.rdbuf(text_.rdbuf())) {}
    ~LogCapture() { std::cerr.rdbuf(old_); }
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;
    LogCapture(LogCapture&&) = delete;
    LogCapture& operator=(LogCapture&&) = delete;
    [[nodiscard]] std::string str() const { return text_.str(); }

  private:
    std::ostringstream text_;
    std::streambuf* old_;
};

} // namespace

TEST_CASE("Accelerate serves every Fortran name but the known ones, at both widths", "[accelerate][fortran_names]") {
    STATIC_REQUIRE(kEntries.size() == detail::kFortranRoutineCount);
    for (const auto width : {cfg::IndexWidth::LP64, cfg::IndexWidth::ILP64}) {
        const bool ilp64 = width == cfg::IndexWidth::ILP64;
        INFO((ilp64 ? "ilp64" : "lp64"));
        useAccelerate(width);
        std::size_t served = 0;
        for (std::uint32_t i = 0; i < kEntries.size(); ++i) {
            INFO(kEntries[i].name);
            void* const symbol = accelerateSymbol(kEntries[i].name, width);
            if (symbol == nullptr) {
                CHECK(std::ranges::find(kAbsent, kEntries[i].name) != kAbsent.end());
                continue;
            }
            ++served;
            REQUIRE(detail::stubTarget(width, static_cast<detail::FortranRoutine>(i)) == symbol);
        }
        CHECK(served >= kEntries.size() - kAbsent.size());
    }
}

TEMPLATE_TEST_CASE("BLAS and LAPACK through the Fortran names give Accelerate's results", "[accelerate][fortran_names]", std::int32_t,
                   std::int64_t) {
    useAccelerate(kWidth<TestType>);
    SECTION("a product: arguments on the stack, two CHARACTER ones") {
        checkGemm<float, TestType>();
        checkGemm<double, TestType>();
        checkGemm<std::complex<float>, TestType>();
        checkGemm<std::complex<double>, TestType>();
    }
    SECTION("a solve") {
        checkSolve<float, TestType>();
        checkSolve<double, TestType>();
        checkSolve<std::complex<float>, TestType>();
        checkSolve<std::complex<double>, TestType>();
    }
    SECTION("a singular value decomposition: INFO on the stack, before two hidden lengths") {
        checkSvd<float, TestType>();
        checkSvd<double, TestType>();
        checkSvd<std::complex<float>, TestType>();
        checkSvd<std::complex<double>, TestType>();
    }
    SECTION("REAL and DOUBLE PRECISION functions") {
        checkRealResults<float, TestType>();
        checkRealResults<double, TestType>();
        checkRealResults<std::complex<float>, TestType>();
        checkRealResults<std::complex<double>, TestType>();
    }
    SECTION("COMPLEX functions") {
        checkComplexResults<float, TestType>();
        checkComplexResults<double, TestType>();
    }
}

TEMPLATE_TEST_CASE("INTEGER, LOGICAL and CHARACTER results and a procedure argument work on Accelerate", "[accelerate][fortran_names]",
                   std::int32_t, std::int64_t) {
    using Int = TestType;
    useAccelerate(kWidth<Int>);
    const Int one = 1;
    const Int three = 3;
    const std::array<double, 3> x{1.0, -5.0, 3.0};
    using Amax = Int(const Int*, const double*, const Int*);
    CHECK(fortran<Amax, Int>("idamax")(&three, x.data(), &one) == 2);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    using IsNan = Int(const double*);
    CHECK(fortran<IsNan, Int>("disnan")(&nan) != 0);
    CHECK(fortran<IsNan, Int>("disnan")(x.data()) == 0);

    // A CHARACTER result: its address and length come before the argument. 112 is BLAS_TRANS.
    std::array<char, 3> text{'?', '?', '?'};
    const Int trans = 112;
    using Transtype = void(char*, std::size_t, const Int*);
    fortran<Transtype, Int>("chla_transtype")(&text[1], 1, &trans);
    CHECK(text == std::array<char, 3>{'?', 'T', '?'});

    // A Fortran string has no NUL at its end, and Accelerate is not told its length.
    using Ilaenv = Int(const Int*, const char*, const char*, const Int*, const Int*, const Int*, const Int*, std::size_t, std::size_t);
    const Int n = 500;
    const Int none = -1;
    auto* ilaenv = fortran<Ilaenv, Int>("ilaenv");
    const Int block = ilaenv(&one, "DGETRF", " ", &n, &n, &none, &none, 6, 1);
    CHECK(block > 1);
    CHECK(ilaenv(&one, "DGETRFZZZZ", " ZZZ", &n, &n, &none, &none, 6, 1) == block);

    // DGEES calls the procedure for each eigenvalue: here it takes those below 2.5.
    std::array<double, 9> a{3.0, 0.0, 0.0, 1.0, 2.0, 0.0, 1.0, 1.0, 1.0}; // upper triangular, 3 2 1
    using Select = Int(const double*, const double*);
    using Gees = void(const char*, const char*, Select*, const Int*, double*, const Int*, Int*, double*, double*, double*, const Int*,
                      double*, const Int*, Int*, Int*, std::size_t, std::size_t);
    std::array<double, 3> re{};
    std::array<double, 3> im{};
    std::array<double, 9> vectors{};
    std::array<double, 64> work{};
    std::array<Int, 3> logical{};
    const Int lwork = 64;
    Int selected = -1;
    Int info = -1;
    fortran<Gees, Int>("dgees")(
        "V", "S", [](const double* r, const double* /*i*/) { return static_cast<Int>(*r < 2.5); }, &three, a.data(), &three, &selected,
        re.data(), im.data(), vectors.data(), &three, work.data(), &lwork, logical.data(), &info, 1, 1);
    CHECK(info == 0);
    CHECK(selected == 2);
    CHECK(std::abs(re[2] - 3.0) < 1e-12);
}

/** @brief DGEMMTR at the width of `Int`, on 1 by 1 matrices of ones; returns what is in C. */
template <class Int>
double callDgemmtr() {
    using Gemmtr = void(const char*, const char*, const char*, const Int*, const Int*, const double*, const double*, const Int*,
                        const double*, const Int*, const double*, double*, const Int*, std::size_t, std::size_t, std::size_t);
    const Int n = 1;
    const double one = 1.0;
    double c = 0.0;
    fortran<Gemmtr, Int>("dgemmtr")("U", "N", "N", &n, &n, &one, &one, &n, &one, &n, &one, &c, &n, 1, 1, 1);
    return c;
}

TEST_CASE("A Fortran name Accelerate lacks goes to the Baseline provider", "[accelerate][fortran_names][gap]") {
    for (const auto width : {cfg::IndexWidth::LP64, cfg::IndexWidth::ILP64}) {
        useAccelerate(width);
        if (accelerateSymbol("dgemmtr", width) != nullptr) { continue; } // a later macOS than 15
        const LogCapture log;
        // The fixture's stores its tag in C.
        CHECK((width == cfg::IndexWidth::ILP64 ? callDgemmtr<std::int64_t>() : callDgemmtr<std::int32_t>()) == 2.0);
        CHECK(log.str().find("Fortran routine 'dgemmtr'") != std::string::npos);
        CHECK(log.str().find("served by the baseline provider '" FORTRAN_PROVIDER_2 "'") != std::string::npos);
    }
}

TEMPLATE_TEST_CASE("A Swap between Accelerate and the Baseline provider moves the C and the Fortran names together",
                   "[accelerate][fortran_names][swap]", std::int32_t, std::int64_t) {
    using Int = TestType;
    const Int three = 3;
    const Int one = 1;
    const std::array<double, 3> x{1.0, 2.0, 3.0};
    using Ddot = double(const Int*, const double*, const Int*, const double*, const Int*);
    using Cblas = double(Int, const double*, Int, const double*, Int);
    auto* ddot = fortran<Ddot, Int>("ddot");
    auto& table = useAccelerate(kWidth<Int>);
    for (int round = 0; round < 2; ++round) {
        CHECK(ddot(&three, x.data(), &one, x.data(), &one) == 14.0);
        CHECK(c<Cblas, Int>("cblas_ddot")(three, x.data(), one, x.data(), one) == 14.0);
        REQUIRE(table.swap(fixture(kWidth<Int>)).has_value()); // answers twice the dot product
        CHECK(ddot(&three, x.data(), &one, x.data(), &one) == 28.0);
        CHECK(c<Cblas, Int>("cblas_ddot")(three, x.data(), one, x.data(), one) == 28.0);
        REQUIRE(table.swap(test::presetConfig("accelerate", kWidth<Int>)).has_value());
    }
}
