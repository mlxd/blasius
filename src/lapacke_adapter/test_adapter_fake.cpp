// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_adapter_fake.cpp
 * @brief LAPACKE Adapter against fake Fortran providers: in-process functions handed out by a
 *        Resolver, so each test controls exactly which Fortran routines the "provider" has and can
 *        inspect the arguments the Adapter passes.
 */
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "lapacke_adapter.hpp"

namespace lpk = blasius::lapacke_adapter;
namespace cfg = blasius::config;
using lpk::IndexWidth;

namespace {

constexpr int kColMajor = 102;

/** @brief A fake provider: mangled symbol -> address. */
struct FakeProvider {
    std::map<std::string, void*> symbols;
    [[nodiscard]] lpk::Resolver resolver() const {
        return [this](const char* s) -> void* {
            const auto it = symbols.find(s);
            return it == symbols.end() ? nullptr : it->second;
        };
    }
};

/** @brief What the last fake Fortran call saw. */
struct Seen {
    int calls = 0;
    std::vector<char> chars;
    std::vector<std::size_t> lengths;
    void reset() { *this = Seen{}; }
};
Seen g_seen;

template <class Int>
void fakeDgesv(const Int* /*n*/, const Int* /*nrhs*/, double* /*a*/, const Int* /*lda*/, Int* ipiv, double* b, const Int* /*ldb*/,
               Int* info) {
    ++g_seen.calls;
    ipiv[0] = 1;
    b[0] = 42.0;
    *info = 0;
}

template <class Int>
double fakeDlange(const char* norm, const Int* /*m*/, const Int* /*n*/, const double* /*a*/, const Int* /*lda*/, double* /*work*/,
                  std::size_t norm_len) {
    ++g_seen.calls;
    g_seen.chars = {*norm};
    g_seen.lengths = {norm_len};
    return 7.0;
}

template <class Int>
void fakeDtrtrs(const char* uplo, const char* trans, const char* diag, const Int* /*n*/, const Int* /*nrhs*/, const double* /*a*/,
                const Int* /*lda*/, double* /*b*/, const Int* /*ldb*/, Int* info, std::size_t uplo_len, std::size_t trans_len,
                std::size_t diag_len) {
    ++g_seen.calls;
    g_seen.chars = {*uplo, *trans, *diag};
    g_seen.lengths = {uplo_len, trans_len, diag_len};
    *info = 0;
}

/** @brief LAPACKE signatures of the routines the cases call, at integer type `Int`. */
template <class Int>
using LapackeDgesv = Int(int, Int, Int, double*, Int, Int*, double*, Int);
template <class Int>
using LapackeDlange = double(int, char, Int, Int, const double*, Int);
template <class Int>
using LapackeDtrtrs = Int(int, char, char, char, Int, Int, const double*, Int, double*, Int);

/** @brief The Adapter's entry for @p name at width @p w, as `Sig`; fails the case when absent. */
template <class Sig>
Sig* adapterEntry(IndexWidth w, const char* name) {
    auto* fn = lpk::entry(w, name);
    REQUIRE(fn != nullptr);
    return reinterpret_cast<Sig*>(fn);
}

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

TEST_CASE("Dependency map: build-time Fortran deps per routine", "[lapacke_adapter][deps]") {
    for (const char* name : {"LAPACKE_dgesv", "LAPACKE_dgesv_work"}) {
        REQUIRE(lpk::builds(name));
        const auto deps = lpk::fortranDeps(name);
        REQUIRE(deps.size() == 1);
        CHECK(deps[0] == "dgesv");
    }
    CHECK(lpk::fortranDeps("LAPACKE_zheev").front() == "zheev");
    CHECK(lpk::fortranDeps("LAPACKE_dlange").front() == "dlange");

    // Internals and the pieces BLASius supplies are not LAPACKE routines.
    for (const char* name : {"LAPACKE_lsame", "LAPACKE_xerbla", "LAPACKE_dge_trans", "LAPACKE_get_nancheck", "LAPACKE_nosuch"}) {
        CHECK_FALSE(lpk::builds(name));
        CHECK(lpk::fortranDeps(name).empty());
    }
    CHECK(lpk::routines().size() > 2400);
}

TEST_CASE("Dependency map: a missing Fortran dep makes the routine a Gap", "[lapacke_adapter][deps]") {
    for (const auto width : {IndexWidth::LP64, IndexWidth::ILP64}) {
        FakeProvider with;
        with.symbols["dgesv_"] = reinterpret_cast<void*>(&fakeDgesv<std::int32_t>);
        const lpk::FortranTable has(width, cfg::FortranMangling{}, with.resolver());
        CHECK(lpk::available(has, "LAPACKE_dgesv"));
        CHECK(lpk::available(has, "LAPACKE_dgesv_work"));
        CHECK_FALSE(lpk::available(has, "LAPACKE_dgetrf"));

        const FakeProvider without; // no Fortran LAPACK at all
        const lpk::FortranTable lacks(width, cfg::FortranMangling{}, without.resolver());
        CHECK_FALSE(lpk::available(lacks, "LAPACKE_dgesv"));
        CHECK_FALSE(lpk::available(lacks, "LAPACKE_nosuch"));
    }
}

TEST_CASE("Dependency map: no routine needs Fortran lsame (absent on Accelerate)", "[lapacke_adapter][deps]") {
    // A provider with every Fortran routine except lsame serves everything.
    static int dummy = 0;
    const lpk::FortranTable table(IndexWidth::LP64, cfg::FortranMangling::accelerate(false),
                                  [](const char* s) -> void* { return std::string{s} == "lsame$NEWLAPACK" ? nullptr : &dummy; });
    for (const auto name : lpk::routines()) {
        INFO(name);
        for (const auto dep : lpk::fortranDeps(name)) {
            CHECK(dep != "lsame");
        }
        CHECK(lpk::available(table, name));
    }
}

TEST_CASE("Fortran table: lookups go through the provider's Fortran mangling", "[lapacke_adapter][table]") {
    FakeProvider accel;
    accel.symbols["dgesv$NEWLAPACK$ILP64"] = reinterpret_cast<void*>(&fakeDgesv<std::int64_t>);

    const lpk::FortranTable right(IndexWidth::ILP64, cfg::FortranMangling::accelerate(true), accel.resolver());
    CHECK(right.routine("dgesv") == accel.symbols["dgesv$NEWLAPACK$ILP64"]);
    CHECK(lpk::available(right, "LAPACKE_dgesv"));

    const lpk::FortranTable wrong(IndexWidth::ILP64, cfg::FortranMangling{}, accel.resolver());
    CHECK(wrong.routine("dgesv") == nullptr);
    CHECK_FALSE(lpk::available(wrong, "LAPACKE_dgesv"));

    // Calls land on the mangled routine.
    lpk::setNancheck(true);
    g_seen.reset();
    const lpk::BoundTable bound(right);
    std::vector<double> a{2.0};
    std::vector<double> b{4.0};
    std::vector<std::int64_t> ipiv(1);
    const auto info = adapterEntry<LapackeDgesv<std::int64_t>>(IndexWidth::ILP64, "LAPACKE_dgesv")(kColMajor, 1, 1, a.data(), 1,
                                                                                                   ipiv.data(), b.data(), 1);
    CHECK(info == 0);
    CHECK(g_seen.calls == 1);
    CHECK(b[0] == 42.0);
    lpk::clearNancheck();
}

TEST_CASE("Fortran table: a slot is resolved once, then fixed", "[lapacke_adapter][table]") {
    int lookups = 0;
    static int target = 0;
    const lpk::FortranTable table(IndexWidth::LP64, cfg::FortranMangling{}, [&lookups](const char*) -> void* {
        ++lookups;
        return &target;
    });
    CHECK(table.routine("dgetrf") == &target);
    CHECK(table.routine("dgetrf") == &target);
    CHECK(lookups == 1);
    CHECK(table.routine("not_a_lapack_routine") == nullptr);
}

/** @brief Check at @p width that every character argument reaches the Fortran routine with its hidden length 1. */
template <class Int>
static void checkHiddenLengths(IndexWidth width) {
    FakeProvider fake;
    fake.symbols["dlange_"] = reinterpret_cast<void*>(&fakeDlange<Int>);
    fake.symbols["dtrtrs_"] = reinterpret_cast<void*>(&fakeDtrtrs<Int>);
    const lpk::FortranTable table(width, cfg::FortranMangling{}, fake.resolver());
    const lpk::BoundTable bound(table);

    std::vector<double> a{1.0, 0.0, 0.0, 1.0};
    std::vector<double> b{1.0, 1.0};

    g_seen.reset();
    const double norm = adapterEntry<LapackeDlange<Int>>(width, "LAPACKE_dlange")(kColMajor, 'M', 2, 2, a.data(), 2);
    CHECK(norm == 7.0);
    REQUIRE(g_seen.calls == 1);
    CHECK(g_seen.chars == std::vector<char>{'M'});
    CHECK(g_seen.lengths == std::vector<std::size_t>{1});

    g_seen.reset();
    const auto info = adapterEntry<LapackeDtrtrs<Int>>(width, "LAPACKE_dtrtrs")(kColMajor, 'U', 'N', 'N', 2, 1, a.data(), 2, b.data(), 2);
    CHECK(info == 0);
    REQUIRE(g_seen.calls == 1);
    CHECK(g_seen.chars == std::vector<char>{'U', 'N', 'N'});
    CHECK(g_seen.lengths == std::vector<std::size_t>{1, 1, 1});
}

TEST_CASE("Hidden string lengths are passed as trailing size_t", "[lapacke_adapter][strlen]") {
    SECTION("LP64") { checkHiddenLengths<std::int32_t>(IndexWidth::LP64); }
    SECTION("ILP64") { checkHiddenLengths<std::int64_t>(IndexWidth::ILP64); }
}

// Fortran REAL functions returning their result the way each Fortran return
// convention does (ADR 0012): `Real` is float under gnu and intel, double
// under f2c, whatever the precision of the routine.
template <class Real, class Int>
static Real fakeSlange(const char* norm, const Int* /*m*/, const Int* /*n*/, const float* /*a*/, const Int* /*lda*/, float* /*work*/,
                       std::size_t norm_len) {
    ++g_seen.calls;
    g_seen.chars = {*norm};
    g_seen.lengths = {norm_len};
    return static_cast<Real>(3.25);
}

template <class Real>
static Real fakeSlamch(const char* cmach, std::size_t /*cmach_len*/) {
    ++g_seen.calls;
    return static_cast<Real>(*cmach == 'P' ? 0.125 : 0.0625);
}

template <class Real>
static Real fakeSlapy2(const float* x, const float* y) {
    ++g_seen.calls;
    return static_cast<Real>(*x + *y);
}

template <class Int>
using LapackeSlange = float(int, char, Int, Int, const float*, Int);
using LapackeSlamch = float(char);
using LapackeSlapy2 = float(float, float);

/** @brief Check at @p width that a REAL function result is read the way each return convention returns it. */
template <class Int>
static void checkReturnConvention(IndexWidth width) {
    using cfg::FortranReturns;
    struct Fakes {
        FortranReturns returns;
        void* slange;
        void* slamch;
        void* slapy2;
    };
    const auto fn = [](auto* f) { return reinterpret_cast<void*>(f); };
    const Fakes conventions[] = {
        {FortranReturns::Gnu,   fn(&fakeSlange<float,  Int>), fn(&fakeSlamch<float>),  fn(&fakeSlapy2<float>) },
        {FortranReturns::Intel, fn(&fakeSlange<float,  Int>), fn(&fakeSlamch<float>),  fn(&fakeSlapy2<float>) },
        {FortranReturns::F2c,   fn(&fakeSlange<double, Int>), fn(&fakeSlamch<double>), fn(&fakeSlapy2<double>)},
    };
    for (const auto& c : conventions) {
        CAPTURE(static_cast<int>(c.returns));
        FakeProvider fake;
        fake.symbols["slange_"] = c.slange;
        fake.symbols["slamch_"] = c.slamch;
        fake.symbols["slapy2_"] = c.slapy2;
        // DOUBLE PRECISION results are double under every convention.
        fake.symbols["dlange_"] = reinterpret_cast<void*>(&fakeDlange<Int>);
        const lpk::FortranTable table(width, cfg::FortranMangling{}, fake.resolver(), c.returns);
        CHECK(table.returns() == c.returns);
        const lpk::BoundTable bound(table);

        const std::vector<float> a{1.0F, 0.0F, 0.0F, 1.0F};
        g_seen.reset();
        CHECK(adapterEntry<LapackeSlange<Int>>(width, "LAPACKE_slange")(kColMajor, 'M', 2, 2, a.data(), 2) == 3.25F);
        CHECK(g_seen.calls == 1);
        CHECK(g_seen.lengths == std::vector<std::size_t>{1}); // the hidden length still follows
        CHECK(adapterEntry<LapackeSlamch>(width, "LAPACKE_slamch")('P') == 0.125F);
        CHECK(adapterEntry<LapackeSlapy2>(width, "LAPACKE_slapy2")(1.5F, 0.25F) == 1.75F);
        const std::vector<double> ad{1.0, 0.0, 0.0, 1.0};
        CHECK(adapterEntry<LapackeDlange<Int>>(width, "LAPACKE_dlange")(kColMajor, 'M', 2, 2, ad.data(), 2) == 7.0);
    }
}

TEST_CASE("REAL function results follow the table's Fortran return convention", "[lapacke_adapter][fortran_returns]") {
    SECTION("LP64") { checkReturnConvention<std::int32_t>(IndexWidth::LP64); }
    SECTION("ILP64") { checkReturnConvention<std::int64_t>(IndexWidth::ILP64); }
}

TEST_CASE("A table is gnu unless told otherwise", "[lapacke_adapter][fortran_returns]") {
    const FakeProvider none;
    CHECK(lpk::FortranTable(IndexWidth::LP64, cfg::FortranMangling{}, none.resolver()).returns() == cfg::FortranReturns::Gnu);
}

TEST_CASE("LAPACKE_xerbla reports through the BLASius logger at Error", "[lapacke_adapter][xerbla]") {
    const FakeProvider none;
    const lpk::FortranTable table(IndexWidth::LP64, cfg::FortranMangling{}, none.resolver());
    const lpk::BoundTable bound(table);
    std::vector<double> a{1.0};
    std::vector<double> b{1.0};
    std::vector<std::int32_t> ipiv(1);

    const CaptureCerr err;
    const auto info = adapterEntry<LapackeDgesv<std::int32_t>>(IndexWidth::LP64, "LAPACKE_dgesv")(
        /*bad layout*/ 0, 1, 1, a.data(), 1, ipiv.data(), b.data(), 1);
    CHECK(info == -1);
    CHECK(err.out.str() == "blasius[error]: LAPACKE: wrong parameter 1 in LAPACKE_dgesv\n");
}

TEST_CASE("NaN check: Adapter flag, netlib default, settable", "[lapacke_adapter][nancheck]") {
    FakeProvider fake;
    fake.symbols["dgesv_"] = reinterpret_cast<void*>(&fakeDgesv<std::int32_t>);
    const lpk::FortranTable table(IndexWidth::LP64, cfg::FortranMangling{}, fake.resolver());
    const lpk::BoundTable bound(table);
    const auto dgesv = adapterEntry<LapackeDgesv<std::int32_t>>(IndexWidth::LP64, "LAPACKE_dgesv");

    std::vector<double> a{std::numeric_limits<double>::quiet_NaN()};
    std::vector<double> b{1.0};
    std::vector<std::int32_t> ipiv(1);

    lpk::clearNancheck();
    CHECK(lpk::nancheck()); // LAPACKE_NANCHECK is unset under ctest

    lpk::setNancheck(true);
    g_seen.reset();
    CHECK(dgesv(kColMajor, 1, 1, a.data(), 1, ipiv.data(), b.data(), 1) == -4);
    CHECK(g_seen.calls == 0);

    lpk::setNancheck(false);
    CHECK_FALSE(lpk::nancheck());
    CHECK(dgesv(kColMajor, 1, 1, a.data(), 1, ipiv.data(), b.data(), 1) == 0);
    CHECK(g_seen.calls == 1);

    lpk::clearNancheck();
    CHECK(lpk::nancheck());
}
