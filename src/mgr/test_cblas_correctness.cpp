// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_cblas_correctness.cpp
 * @brief CBLAS levels 1, 2 and 3 dispatch through the exported weak stubs and
 *        give the right numbers, at both index widths.
 */
// The tests spell their 64-bit indices `long long`.
#define BLASIUS_INT64 long long
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cstddef>

#include "blasius/blasius.h"
#include "dispatch_table.hpp"
#include "test_presets.hpp"

using namespace blasius;
namespace cfg = blasius::config;
using Catch::Matchers::WithinAbs;

#ifndef TEST_PROVIDER_LIB
#error "TEST_PROVIDER_LIB must be defined to the fixture library path"
#endif

namespace {
constexpr int kRowMajor = 101;
constexpr int kNoTrans = 111;

/**
 * @brief Point the global table (used by the weak stubs) at the fixture provider for both index
 *        widths.
 */
void useFixtureProvider() {
    auto& table = DispatchTable::instance();
    table.reset();
    REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, TEST_PROVIDER_LIB)).has_value());
    REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::ILP64, TEST_PROVIDER_LIB)).has_value());
}
} // namespace

TEST_CASE("CBLAS level 1 through weak stubs", "[cblas][correctness]") {
    useFixtureProvider();

    SECTION("sdot / ddot") {
        const std::array<float, 3> xf{1.0F, 2.0F, 3.0F};
        const std::array<float, 3> yf{4.0F, 5.0F, 6.0F};
        REQUIRE(cblas_sdot(3, xf.data(), 1, yf.data(), 1) == 32.0F);

        const std::array<double, 3> x{1.0, 2.0, 3.0};
        const std::array<double, 3> y{4.0, 5.0, 6.0};
        REQUIRE(cblas_ddot(3, x.data(), 1, y.data(), 1) == 32.0);
    }

    SECTION("daxpy") {
        const std::array<double, 3> x{1.0, 2.0, 3.0};
        std::array<double, 3> y{1.0, 1.0, 1.0};
        cblas_daxpy(3, 2.0, x.data(), 1, y.data(), 1);
        REQUIRE(y == std::array<double, 3>{3.0, 5.0, 7.0});
    }

    SECTION("dnrm2 / dasum / idamax") {
        const std::array<double, 2> v{3.0, 4.0};
        REQUIRE_THAT(cblas_dnrm2(2, v.data(), 1), WithinAbs(5.0, 1e-12));

        const std::array<double, 3> w{1.0, -2.0, 3.0};
        REQUIRE(cblas_dasum(3, w.data(), 1) == 6.0);

        const std::array<double, 3> m{1.0, -5.0, 3.0};
        REQUIRE(cblas_idamax(3, m.data(), 1) == 1);
    }

    SECTION("zaxpy (complex as interleaved doubles)") {
        const std::array<double, 2> alpha{2.0, 1.0};
        const std::array<double, 2> x{1.0, 1.0}; // 1 + 1i
        std::array<double, 2> y{0.0, 0.0};
        cblas_zaxpy(1, alpha.data(), x.data(), 1, y.data(), 1);
        REQUIRE(y == std::array<double, 2>{1.0, 3.0}); // (2+1i)(1+1i) = 1+3i
    }
}

TEST_CASE("CBLAS level 2 through weak stubs", "[cblas][correctness]") {
    useFixtureProvider();

    SECTION("dgemv") {
        const std::array<double, 4> a{1.0, 2.0, 3.0, 4.0}; // row-major 2x2
        const std::array<double, 2> x{1.0, 1.0};
        std::array<double, 2> y{0.0, 0.0};
        cblas_dgemv(kRowMajor, kNoTrans, 2, 2, 1.0, a.data(), 2, x.data(), 1, 0.0, y.data(), 1);
        REQUIRE(y == std::array<double, 2>{3.0, 7.0});
    }

    SECTION("dger") {
        std::array<double, 4> a{};
        const std::array<double, 2> x{1.0, 2.0};
        const std::array<double, 2> y{3.0, 4.0};
        cblas_dger(kRowMajor, 2, 2, 1.0, x.data(), 1, y.data(), 1, a.data(), 2);
        REQUIRE(a == std::array<double, 4>{3.0, 4.0, 6.0, 8.0});
    }
}

TEST_CASE("CBLAS level 3 through weak stubs", "[cblas][correctness]") {
    useFixtureProvider();

    SECTION("dgemm") {
        const std::array<double, 4> a{1.0, 2.0, 3.0, 4.0};
        const std::array<double, 4> b{5.0, 6.0, 7.0, 8.0};
        std::array<double, 4> c{};
        cblas_dgemm(kRowMajor, kNoTrans, kNoTrans, 2, 2, 2, 1.0, a.data(), 2, b.data(), 2, 0.0, c.data(), 2);
        REQUIRE(c == std::array<double, 4>{19.0, 22.0, 43.0, 50.0});
    }

    SECTION("sgemm") {
        const std::array<float, 4> a{1.0F, 2.0F, 3.0F, 4.0F};
        const std::array<float, 4> b{5.0F, 6.0F, 7.0F, 8.0F};
        std::array<float, 4> c{};
        cblas_sgemm(kRowMajor, kNoTrans, kNoTrans, 2, 2, 2, 1.0F, a.data(), 2, b.data(), 2, 0.0F, c.data(), 2);
        REQUIRE(c == std::array<float, 4>{19.0F, 22.0F, 43.0F, 50.0F});
    }
}

TEST_CASE("ILP64 surface (cblas_*_64) through weak stubs", "[cblas][correctness][ilp64]") {
    useFixtureProvider();

    SECTION("ddot_64") {
        const std::array<double, 3> x{1.0, 2.0, 3.0};
        const std::array<double, 3> y{4.0, 5.0, 6.0};
        REQUIRE(cblas_ddot_64(3LL, x.data(), 1LL, y.data(), 1LL) == 32.0);
    }

    SECTION("idamax_64") {
        const std::array<double, 3> m{1.0, -5.0, 3.0};
        REQUIRE(cblas_idamax_64(3LL, m.data(), 1LL) == 1);
    }

    SECTION("dgemm_64") {
        const std::array<double, 4> a{1.0, 2.0, 3.0, 4.0};
        const std::array<double, 4> b{5.0, 6.0, 7.0, 8.0};
        std::array<double, 4> c{};
        cblas_dgemm_64(kRowMajor, kNoTrans, kNoTrans, 2LL, 2LL, 2LL, 1.0, a.data(), 2LL, b.data(), 2LL, 0.0, c.data(), 2LL);
        REQUIRE(c == std::array<double, 4>{19.0, 22.0, 43.0, 50.0});
    }
}

#ifndef _WIN32
TEST_CASE("Real system BLAS provider (optional)", "[cblas][system]") {
    // Probe common sonames, and Homebrew's OpenBLAS by path; validate against the
    // same expected values as the fixture when one is present.
    DispatchTable table;
#ifdef __APPLE__
    const char* candidates[] = {"/opt/homebrew/opt/openblas/lib/libopenblas.dylib", "/usr/local/opt/openblas/lib/libopenblas.dylib"};
#else
    const char* candidates[] = {"libopenblas.so", "libopenblas.so.0", "libcblas.so.3", "libcblas.so"};
#endif
    bool loaded = false;
    for (const char* soname : candidates) {
        if (table.loadProvider(blasius::test::presetConfig("openblas", cfg::IndexWidth::LP64, soname)).has_value()) {
            loaded = true;
            break;
        }
    }
    if (!loaded) { SKIP("no system BLAS found"); }

    using dgemm_t = void(const int, const int, const int, const int, const int, const int, const double, const double*, const int,
                         const double*, const int, const double, double*, const int);
    auto* dgemm = table.lookup("cblas_dgemm", cfg::IndexWidth::LP64).as<dgemm_t>();
    REQUIRE(dgemm != nullptr);

    const std::array<double, 4> a{1.0, 2.0, 3.0, 4.0};
    const std::array<double, 4> b{5.0, 6.0, 7.0, 8.0};
    std::array<double, 4> c{};
    dgemm(kRowMajor, kNoTrans, kNoTrans, 2, 2, 2, 1.0, a.data(), 2, b.data(), 2, 0.0, c.data(), 2);
    REQUIRE(c == std::array<double, 4>{19.0, 22.0, 43.0, 50.0});
}
#endif

TEST_CASE("Replacing a provider re-resolves the weak stubs", "[cblas][dispatch]") {
    // The stubs cache their resolved pointer to keep the hot path off the table
    // mutex, so a provider swap has to invalidate that cache — otherwise calls
    // keep landing in the previous provider (which the table may already have
    // let go of). The fixture exposes a second, `alt_`-prefixed surface whose
    // results are deliberately twice the real ones, making the swap visible.
    auto& table = DispatchTable::instance();
    const std::array<double, 3> x{1.0, 2.0, 3.0};
    const std::array<double, 3> y{4.0, 5.0, 6.0};

    table.reset();
    REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, TEST_PROVIDER_LIB)).has_value());
    REQUIRE_THAT(cblas_ddot(3, x.data(), 1, y.data(), 1), WithinAbs(32.0, 1e-12));
    REQUIRE_THAT(cblas_dasum(3, x.data(), 1), WithinAbs(6.0, 1e-12));

    cfg::ProviderConfig alt{.lib_path = TEST_PROVIDER_LIB, .prefix = "alt_", .suffix = "", .index_width = cfg::IndexWidth::LP64};
    REQUIRE(table.loadProvider(alt).has_value());
    REQUIRE_THAT(cblas_ddot(3, x.data(), 1, y.data(), 1), WithinAbs(64.0, 1e-12));
    REQUIRE_THAT(cblas_dasum(3, x.data(), 1), WithinAbs(12.0, 1e-12));

    // ...and back, so the invalidation is not a one-way latch.
    REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, TEST_PROVIDER_LIB)).has_value());
    REQUIRE_THAT(cblas_ddot(3, x.data(), 1, y.data(), 1), WithinAbs(32.0, 1e-12));

    table.reset();
}

TEST_CASE("LP64 index-returning stubs keep the low 32 bits of the provider's result", "[cblas][idamax]") {
    // The fixture's junk_ surface returns 0xDEADBEEF00000000 | index from both
    // idamax entry points.
    auto& table = DispatchTable::instance();
    table.reset();
    cfg::ProviderConfig lp64{.lib_path = TEST_PROVIDER_LIB, .prefix = "junk_", .suffix = "", .index_width = cfg::IndexWidth::LP64};
    cfg::ProviderConfig ilp64{.lib_path = TEST_PROVIDER_LIB, .prefix = "junk_", .suffix = "64_", .index_width = cfg::IndexWidth::ILP64};
    REQUIRE(table.loadProvider(lp64).has_value());
    REQUIRE(table.loadProvider(ilp64).has_value());

    const std::array<double, 3> m{1.0, -7.0, 3.0};
    // LP64: truncated to (size_t)(uint32_t) of the result, so just the index.
    REQUIRE(cblas_idamax(3, m.data(), 1) == 1);
    // ILP64: a 64-bit result is passed through as returned.
    REQUIRE(cblas_idamax_64(3LL, m.data(), 1LL) == (std::size_t{0xDEADBEEF00000000ULL} | 1U));

    table.reset();
}
