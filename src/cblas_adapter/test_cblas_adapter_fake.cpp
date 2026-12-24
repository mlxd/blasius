// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_cblas_adapter_fake.cpp
 * @brief CBLAS Adapter against fake Fortran providers: in-process functions handed out by a
 *        Resolver, so each test controls exactly which Fortran routines the "provider" has, how it
 *        returns function results, and can inspect the arguments the Adapter passes.
 */
#include <algorithm>
#include <array>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "cblas_adapter.hpp"

namespace cba = blasius::cblas_adapter;
namespace cfg = blasius::config;
using cba::IndexWidth;

namespace {

/** @brief The CBLAS enum values the cases pass (CblasRowMajor, ...), spelled here so no cblas.h is needed. */
constexpr int kRowMajor = 101;
constexpr int kColMajor = 102;
constexpr int kNoTrans = 111;
constexpr int kUpper = 121;
constexpr int kLeft = 141;
constexpr int kNonUnit = 131;

/** @brief The index width of the CBLAS integer type `Int`. */
template <class Int>
constexpr IndexWidth widthOf() {
    return sizeof(Int) == 4 ? IndexWidth::LP64 : IndexWidth::ILP64;
}

/** @brief A fake provider: mangled symbol -> address. */
struct FakeProvider {
    std::map<std::string, void*> symbols;
    [[nodiscard]] blasius::lapacke_adapter::Resolver resolver() const {
        return [this](const char* s) -> void* {
            const auto it = symbols.find(s);
            return it == symbols.end() ? nullptr : it->second;
        };
    }
};

/** @brief @p fn as the address a Resolver hands out. */
template <class Fn>
void* addr(Fn* fn) {
    return reinterpret_cast<void*>(fn);
}

/** @brief What the last fake Fortran call saw. */
struct Seen {
    int calls = 0;
    std::vector<char> chars;
    std::vector<std::size_t> lengths;
    std::vector<long long> ints;
    std::vector<double> values;
    void reset() { *this = Seen{}; }
};
Seen g_seen;

template <class Int>
void fakeDgemv(const char* trans, const Int* m, const Int* n, const double* /*alpha*/, const double* /*a*/, const Int* /*lda*/,
               const double* /*x*/, const Int* /*incx*/, const double* /*beta*/, double* /*y*/, const Int* /*incy*/,
               std::size_t trans_len) {
    ++g_seen.calls;
    g_seen.chars = {*trans};
    g_seen.lengths = {trans_len};
    g_seen.ints = {*m, *n};
}

template <class Int>
void fakeDtrsm(const char* side, const char* uplo, const char* transa, const char* diag, const Int* m, const Int* n,
               const double* /*alpha*/, const double* /*a*/, const Int* /*lda*/, double* /*b*/, const Int* /*ldb*/, std::size_t side_len,
               std::size_t uplo_len, std::size_t transa_len, std::size_t diag_len) {
    ++g_seen.calls;
    g_seen.chars = {*side, *uplo, *transa, *diag};
    g_seen.lengths = {side_len, uplo_len, transa_len, diag_len};
    g_seen.ints = {*m, *n};
}

/**
 * @brief zgeru, recording its x vector: row-major zgerc passes the conjugated copy of the caller's
 *        Y there (A^T += alpha conj(y) x^T).
 */
template <class Int>
void fakeZgeru(const Int* m, const Int* n, const void* /*alpha*/, const void* x, const Int* incx, const void* /*y*/, const Int* /*incy*/,
               void* /*a*/, const Int* /*lda*/) {
    ++g_seen.calls;
    g_seen.ints = {*m, *n, *incx};
    const auto* v = static_cast<const double*>(x);
    g_seen.values.assign(v, v + (2 * static_cast<std::size_t>(*m)));
}

template <class Int>
Int fakeIsamax(const Int* /*n*/, const float* /*x*/, const Int* /*incx*/) {
    ++g_seen.calls;
    return static_cast<Int>(g_seen.ints.empty() ? 0 : g_seen.ints.front());
}

/** @brief A Fortran COMPLEX result; the fakes below return function results, one per convention (ADR 0012). */
template <class T>
struct Cplx {
    T re;
    T im;
};

template <class Int>
float fakeSdotGnu(const Int* n, const float* /*x*/, const Int* /*incx*/, const float* /*y*/, const Int* /*incy*/) {
    return 1.5F * static_cast<float>(*n);
}
template <class Int>
double fakeSdotF2c(const Int* n, const float* /*x*/, const Int* /*incx*/, const float* /*y*/, const Int* /*incy*/) {
    return 1.5 * static_cast<double>(*n);
}
template <class Int>
float fakeSnrm2Gnu(const Int* /*n*/, const float* /*x*/, const Int* /*incx*/) {
    return 2.25F;
}
template <class Int>
double fakeSnrm2F2c(const Int* /*n*/, const float* /*x*/, const Int* /*incx*/) {
    return 2.25;
}
template <class Int>
Cplx<float> fakeCdotuGnu(const Int* n, const void* /*x*/, const Int* /*incx*/, const void* /*y*/, const Int* /*incy*/) {
    return {.re = static_cast<float>(*n), .im = -3.0F};
}
template <class Int>
void fakeCdotuHidden(Cplx<float>* r, const Int* n, const void* /*x*/, const Int* /*incx*/, const void* /*y*/, const Int* /*incy*/) {
    *r = {.re = static_cast<float>(*n), .im = -3.0F};
}
template <class Int>
Cplx<double> fakeZdotcGnu(const Int* n, const void* /*x*/, const Int* /*incx*/, const void* /*y*/, const Int* /*incy*/) {
    return {.re = 0.5 * static_cast<double>(*n), .im = 4.0};
}
template <class Int>
void fakeZdotcHidden(Cplx<double>* r, const Int* n, const void* /*x*/, const Int* /*incx*/, const void* /*y*/, const Int* /*incy*/) {
    *r = {.re = 0.5 * static_cast<double>(*n), .im = 4.0};
}

/** @brief The Adapter's entry for @p name at the width of `Int`, as `Sig`; fails the case when absent. */
template <class Sig, class Int>
Sig* adapterEntry(const char* name) {
    auto* fn = cba::entry(widthOf<Int>(), name);
    REQUIRE(fn != nullptr);
    return reinterpret_cast<Sig*>(fn);
}

/** @brief CBLAS signatures of the routines the cases call, at integer type `Int`. */
template <class Int>
using Dgemv = void(int, int, Int, Int, double, const double*, Int, const double*, Int, double, double*, Int);
template <class Int>
using Dtrsm = void(int, int, int, int, int, Int, Int, double, const double*, Int, double*, Int);
template <class Int>
using Zgerc = void(int, Int, Int, const void*, const void*, Int, const void*, Int, void*, Int);
template <class Int>
using Zherk = void(int, int, int, Int, Int, double, const void*, Int, double, void*, Int);
template <class Int>
using Isamax = std::size_t(Int, const float*, Int);
template <class Int>
using Sdot = float(Int, const float*, Int, const float*, Int);
template <class Int>
using Snrm2 = float(Int, const float*, Int);
template <class Int>
using DotSub = void(Int, const void*, Int, const void*, Int, void*);

/** @brief Route std::cerr into a string for the guard's lifetime. */
struct CaptureCerr {
    std::ostringstream out;
    std::streambuf* old = std::cerr.rdbuf(out.rdbuf());
    CaptureCerr() = default;
    CaptureCerr(const CaptureCerr&) = delete;
    CaptureCerr& operator=(const CaptureCerr&) = delete;
    CaptureCerr(CaptureCerr&&) = delete;
    CaptureCerr& operator=(CaptureCerr&&) = delete;
    ~CaptureCerr() { std::cerr.rdbuf(old); }
};

} // namespace

TEST_CASE("Module API: routines, Fortran deps and entries", "[cblas_adapter][deps]") {
    const auto names = cba::routines();
    CHECK(names.size() == 142); // BLASius's CBLAS table (cblas_functions.inc)
    CHECK(std::ranges::is_sorted(names));
    for (const auto name : names) {
        CHECK(cba::builds(name));
        CHECK(cba::entry(IndexWidth::LP64, name) != nullptr);
        CHECK(cba::entry(IndexWidth::ILP64, name) != nullptr);
        CHECK_FALSE(cba::fortranDeps(name).empty());
    }
    const auto gerc = cba::fortranDeps("cblas_zgerc");
    CHECK(std::vector<std::string_view>(gerc.begin(), gerc.end()) == std::vector<std::string_view>{"zgerc", "zgeru"});
    CHECK(cba::fortranDeps("cblas_cdotc_sub").front() == "cdotc");
    CHECK(cba::fortranDeps("cblas_isamax").front() == "isamax");
    // Upstream routines outside BLASius's Surface, and netlib's error handler.
    for (const char* name : {"cblas_xerbla", "cblas_dgemmtr", "cblas_crotg", "cblas_scabs1", "cblas_nosuch"}) {
        CHECK_FALSE(cba::builds(name));
        CHECK(cba::fortranDeps(name).empty());
        CHECK(cba::entry(IndexWidth::LP64, name) == nullptr);
    }
}

TEMPLATE_TEST_CASE("One Fortran table holds BLAS and LAPACK names", "[cblas_adapter][table]", int, long long) {
    using Int = TestType;
    FakeProvider p;
    p.symbols["zgerc_"] = addr(&fakeZgeru<Int>); // any address will do
    cba::FortranTable table(widthOf<Int>(), cfg::FortranMangling{}, p.resolver());
    CHECK(table.routine("zgerc") == p.symbols["zgerc_"]);
    CHECK(table.routine("dgemm") == nullptr);
    CHECK(table.routine("dgetrf") == nullptr);         // a LAPACK slot of the same table
    CHECK_FALSE(cba::available(table, "cblas_zgerc")); // row-major needs zgeru too

    p.symbols["zgeru_"] = addr(&fakeZgeru<Int>);
    cba::FortranTable both(widthOf<Int>(), cfg::FortranMangling{}, p.resolver());
    CHECK(cba::available(both, "cblas_zgerc"));
    CHECK(cba::available(both, "cblas_zgeru"));
    CHECK_FALSE(cba::available(both, "cblas_dgemm"));
    CHECK_FALSE(cba::available(both, "cblas_nosuch"));
}

TEMPLATE_TEST_CASE("Hidden lengths are passed, one per character", "[cblas_adapter][strlen]", int, long long) {
    using Int = TestType;
    FakeProvider p;
    p.symbols["dgemv_"] = addr(&fakeDgemv<Int>);
    p.symbols["dtrsm_"] = addr(&fakeDtrsm<Int>);
    cba::FortranTable table(widthOf<Int>(), cfg::FortranMangling{}, p.resolver());
    const cba::BoundTable bound(table);
    std::array<double, 16> a{};
    std::array<double, 4> x{};
    std::array<double, 4> y{};

    g_seen.reset();
    adapterEntry<Dgemv<Int>, Int>("cblas_dgemv")(kColMajor, kNoTrans, 3, 2, 1.0, a.data(), 3, x.data(), 1, 0.0, y.data(), 1);
    CHECK(g_seen.calls == 1);
    CHECK(g_seen.chars == std::vector<char>{'N'});
    CHECK(g_seen.lengths == std::vector<std::size_t>{1});
    CHECK(g_seen.ints == std::vector<long long>{3, 2});

    // Row-major: the transpose flips and M and N swap.
    g_seen.reset();
    adapterEntry<Dgemv<Int>, Int>("cblas_dgemv")(kRowMajor, kNoTrans, 3, 2, 1.0, a.data(), 2, x.data(), 1, 0.0, y.data(), 1);
    CHECK(g_seen.chars == std::vector<char>{'T'});
    CHECK(g_seen.lengths == std::vector<std::size_t>{1});
    CHECK(g_seen.ints == std::vector<long long>{2, 3});

    g_seen.reset();
    adapterEntry<Dtrsm<Int>, Int>("cblas_dtrsm")(kRowMajor, kLeft, kUpper, kNoTrans, kNonUnit, 3, 2, 1.0, a.data(), 3, a.data(), 2);
    CHECK(g_seen.chars == std::vector<char>{'R', 'L', 'N', 'N'});
    CHECK(g_seen.lengths == std::vector<std::size_t>{1, 1, 1, 1});
    CHECK(g_seen.ints == std::vector<long long>{2, 3});
}

TEMPLATE_TEST_CASE("Row-major zgerc passes a conjugated, contiguous copy of Y", "[cblas_adapter][rowmajor]", int, long long) {
    using Int = TestType;
    FakeProvider p;
    p.symbols["zgerc_"] = addr(&fakeZgeru<Int>);
    p.symbols["zgeru_"] = addr(&fakeZgeru<Int>);
    cba::FortranTable table(widthOf<Int>(), cfg::FortranMangling{}, p.resolver());
    const cba::BoundTable bound(table);
    const std::array<double, 2> alpha{1.0, 0.0};
    std::array<double, 4> x{};
    std::array<double, 16> a{};
    // Y holds 3 elements at stride -2: logical element k sits at (2 - k) * 2.
    const std::array<double, 10> y{1, 10, 0, 0, 2, 20, 0, 0, 3, 30};

    g_seen.reset();
    adapterEntry<Zgerc<Int>, Int>("cblas_zgerc")(kRowMajor, 2, 3, alpha.data(), x.data(), 1, y.data(), -2, a.data(), 3);
    REQUIRE(g_seen.calls == 1);
    CHECK(g_seen.ints == std::vector<long long>{3, 2, 1}); // N and M swapped, stride 1
    CHECK(g_seen.values == std::vector<double>{3, -30, 2, -20, 1, -10});
}

TEMPLATE_TEST_CASE("i?amax returns the 0-based CBLAS index", "[cblas_adapter][iamax]", int, long long) {
    using Int = TestType;
    FakeProvider p;
    p.symbols["isamax_"] = addr(&fakeIsamax<Int>);
    cba::FortranTable table(widthOf<Int>(), cfg::FortranMangling{}, p.resolver());
    const cba::BoundTable bound(table);
    std::array<float, 4> x{};
    g_seen.reset();
    g_seen.ints = {3};
    CHECK(adapterEntry<Isamax<Int>, Int>("cblas_isamax")(4, x.data(), 1) == 2);
    g_seen.ints = {0}; // n <= 0
    CHECK(adapterEntry<Isamax<Int>, Int>("cblas_isamax")(0, x.data(), 1) == 0);
}

TEMPLATE_TEST_CASE("Function results follow the table's Fortran return convention", "[cblas_adapter][returns]", int, long long) {
    using Int = TestType;
    const auto run = [](cfg::FortranReturns returns, const FakeProvider& p) {
        cba::FortranTable table(widthOf<Int>(), cfg::FortranMangling{}, p.resolver(), returns);
        const cba::BoundTable bound(table);
        std::array<float, 8> v{};
        CHECK(adapterEntry<Sdot<Int>, Int>("cblas_sdot")(4, v.data(), 1, v.data(), 1) == 6.0F);
        CHECK(adapterEntry<Snrm2<Int>, Int>("cblas_snrm2")(4, v.data(), 1) == 2.25F);
        std::array<float, 2> cdotu{};
        adapterEntry<DotSub<Int>, Int>("cblas_cdotu_sub")(5, v.data(), 1, v.data(), 1, cdotu.data());
        CHECK(cdotu == std::array<float, 2>{5.0F, -3.0F});
        std::array<double, 2> zdotc{};
        adapterEntry<DotSub<Int>, Int>("cblas_zdotc_sub")(3, v.data(), 1, v.data(), 1, zdotc.data());
        CHECK(zdotc == std::array<double, 2>{1.5, 4.0});
    };
    SECTION("gnu: REAL as float, COMPLEX in registers") {
        FakeProvider p;
        p.symbols = {
            {"sdot_",  addr(&fakeSdotGnu<Int>) },
            {"snrm2_", addr(&fakeSnrm2Gnu<Int>)},
            {"cdotu_", addr(&fakeCdotuGnu<Int>)},
            {"zdotc_", addr(&fakeZdotcGnu<Int>)},
        };
        run(cfg::FortranReturns::Gnu, p);
    }
    SECTION("intel: REAL as float, COMPLEX through a hidden first argument") {
        FakeProvider p;
        p.symbols = {
            {"sdot_",  addr(&fakeSdotGnu<Int>)    },
            {"snrm2_", addr(&fakeSnrm2Gnu<Int>)   },
            {"cdotu_", addr(&fakeCdotuHidden<Int>)},
            {"zdotc_", addr(&fakeZdotcHidden<Int>)},
        };
        run(cfg::FortranReturns::Intel, p);
    }
    SECTION("f2c: REAL as double, COMPLEX through a hidden first argument") {
        FakeProvider p;
        p.symbols = {
            {"sdot_",  addr(&fakeSdotF2c<Int>)    },
            {"snrm2_", addr(&fakeSnrm2F2c<Int>)   },
            {"cdotu_", addr(&fakeCdotuHidden<Int>)},
            {"zdotc_", addr(&fakeZdotcHidden<Int>)},
        };
        run(cfg::FortranReturns::F2c, p);
    }
}

TEMPLATE_TEST_CASE("A bad enum argument is logged with its CBLAS number and never reaches the provider", "[cblas_adapter][errors]", int,
                   long long) {
    using Int = TestType;
    FakeProvider p;
    p.symbols["dgemv_"] = addr(&fakeDgemv<Int>);
    p.symbols["dtrsm_"] = addr(&fakeDtrsm<Int>);
    cba::FortranTable table(widthOf<Int>(), cfg::FortranMangling{}, p.resolver());
    const cba::BoundTable bound(table);
    std::array<double, 16> a{};
    std::array<double, 4> x{};
    std::array<double, 4> y{};
    const auto dgemv = adapterEntry<Dgemv<Int>, Int>("cblas_dgemv");
    const auto dtrsm = adapterEntry<Dtrsm<Int>, Int>("cblas_dtrsm");
    const auto zherk = adapterEntry<Zherk<Int>, Int>("cblas_zherk");

    struct Case {
        const char* what = nullptr;
        std::function<void()> call;
        const char* expect = nullptr;
    };
    const std::vector<Case> cases{
        Case{
             .what = "layout",
             .call = [&] { dgemv(7, kNoTrans, 2, 2, 1.0, a.data(), 2, x.data(), 1, 0.0, y.data(), 1); },
             .expect = "parameter 1 to routine cblas_dgemv was incorrect (value 7)",
             },
        Case{
             .what = "col-major trans",
             .call = [&] { dgemv(kColMajor, 0, 2, 2, 1.0, a.data(), 2, x.data(), 1, 0.0, y.data(), 1); },
             .expect = "parameter 2 to routine cblas_dgemv",
             },
        Case{
             .what = "row-major trans",
             .call = [&] { dgemv(kRowMajor, 0, 2, 2, 1.0, a.data(), 2, x.data(), 1, 0.0, y.data(), 1); },
             .expect = "parameter 2 to routine cblas_dgemv",
             },
        Case{
             .what = "row-major diag",
             .call = [&] { dtrsm(kRowMajor, kLeft, kUpper, kNoTrans, 9, 2, 2, 1.0, a.data(), 2, a.data(), 2); },
             .expect = "parameter 5 to routine cblas_dtrsm",
             },
        Case{
             .what = "row-major side",
             .call = [&] { dtrsm(kRowMajor, 9, kUpper, kNoTrans, kNonUnit, 2, 2, 1.0, a.data(), 2, a.data(), 2); },
             .expect = "parameter 2 to routine cblas_dtrsm",
             },
        // netlib's own row-major zherk reports a bad Uplo as parameter 3; Uplo is the 2nd argument.
        Case{
             .what = "row-major uplo",
             .call = [&] { zherk(kRowMajor, 0, kNoTrans, 2, 2, 1.0, a.data(), 2, 0.0, a.data(), 2); },
             .expect = "parameter 2 to routine cblas_zherk",
             },
    };
    for (const auto& c : cases) {
        CAPTURE(c.what);
        g_seen.reset();
        const CaptureCerr err;
        c.call();
        CHECK(g_seen.calls == 0);
        CHECK(err.out.str().find(c.expect) != std::string::npos);
        CHECK(err.out.str().find("error") != std::string::npos);
    }
}
