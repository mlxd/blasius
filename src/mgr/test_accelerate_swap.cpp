// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_accelerate_swap.cpp
 * @brief macOS only: Apple Accelerate as the Active provider, at both index widths: a matrix
 *        product, a LAPACK solve and the complex dot products, then a Swap away and back.
 *
 * Each width covers three routes: `cblas_dgemm` is Accelerate's own CBLAS, `LAPACKE_dgesv` goes
 * through the LAPACKE Adapter (Accelerate has no LAPACKE), and the complex dot products return
 * COMPLEX. Every expected value is exact.
 */
// The tests spell their 64-bit indices `long long`.
#define BLASIUS_INT64 long long
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <optional>

#include "blasius/blasius.h"
#include "dispatch_table.hpp"
#include "test_presets.hpp"

using namespace blasius;
namespace cfg = blasius::config;

namespace {

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;
constexpr auto kColMajor = 102;
constexpr auto kNoTrans = 111;

/** @brief The Swap fixture of test_swap.cpp, tag 2: its ddot is twice the right answer. */
cfg::ProviderConfig fixture(cfg::IndexWidth width) {
    return {.lib_path = SWAP_PROVIDER_B, .prefix = "fx_", .suffix = width == ILP64 ? "64_" : "", .index_width = width};
}

double ddot(cfg::IndexWidth width) {
    const std::array<double, 3> x{1.0, 2.0, 3.0};
    return width == ILP64 ? cblas_ddot_64(3, x.data(), 1, x.data(), 1) : cblas_ddot(3, x.data(), 1, x.data(), 1);
}

/** @brief Every check that the Active provider at `width` is a working Accelerate. */
void checkAccelerate(cfg::IndexWidth width) {
    CHECK(ddot(width) == 14.0);

    // Column-major [1 3; 2 4] times [5 7; 6 8].
    const std::array<double, 4> a{1.0, 2.0, 3.0, 4.0};
    const std::array<double, 4> b{5.0, 6.0, 7.0, 8.0};
    std::array<double, 4> c{};
    if (width == ILP64) {
        cblas_dgemm_64(kColMajor, kNoTrans, kNoTrans, 2, 2, 2, 1.0, a.data(), 2, b.data(), 2, 0.0, c.data(), 2);
    } else {
        cblas_dgemm(kColMajor, kNoTrans, kNoTrans, 2, 2, 2, 1.0, a.data(), 2, b.data(), 2, 0.0, c.data(), 2);
    }
    CHECK(c == std::array<double, 4>{23.0, 34.0, 31.0, 46.0});

    // [2 1; 1 3] x = [5; 10] has the solution [1; 3].
    std::array<double, 4> lu{2.0, 1.0, 1.0, 3.0};
    std::array<double, 2> x{5.0, 10.0};
    if (width == ILP64) {
        std::array<long long, 2> pivots{};
        REQUIRE(LAPACKE_dgesv_64(kColMajor, 2, 1, lu.data(), 2, pivots.data(), x.data(), 2) == 0);
        CHECK(pivots == std::array<long long, 2>{1, 2});
    } else {
        std::array<int, 2> pivots{};
        REQUIRE(LAPACKE_dgesv(kColMajor, 2, 1, lu.data(), 2, pivots.data(), x.data(), 2) == 0);
        CHECK(pivots == std::array<int, 2>{1, 2});
    }
    CHECK(std::abs(x[0] - 1.0) < 1e-14);
    CHECK(std::abs(x[1] - 3.0) < 1e-14);

    // conj(1+2i)(5+6i) + conj(3+4i)(7+8i) = 70 - 8i; unconjugated, -18 + 68i.
    const std::array<double, 4> p{1.0, 2.0, 3.0, 4.0};
    const std::array<double, 4> q{5.0, 6.0, 7.0, 8.0};
    const std::array<float, 4> pf{1.0F, 2.0F, 3.0F, 4.0F};
    const std::array<float, 4> qf{5.0F, 6.0F, 7.0F, 8.0F};
    std::array<double, 2> z{};
    std::array<double, 2> zu{};
    std::array<float, 2> s{};
    if (width == ILP64) {
        cblas_zdotc_sub_64(2, p.data(), 1, q.data(), 1, z.data());
        cblas_zdotu_sub_64(2, p.data(), 1, q.data(), 1, zu.data());
        cblas_cdotc_sub_64(2, pf.data(), 1, qf.data(), 1, s.data());
    } else {
        cblas_zdotc_sub(2, p.data(), 1, q.data(), 1, z.data());
        cblas_zdotu_sub(2, p.data(), 1, q.data(), 1, zu.data());
        cblas_cdotc_sub(2, pf.data(), 1, qf.data(), 1, s.data());
    }
    CHECK(z == std::array<double, 2>{70.0, -8.0});
    CHECK(zu == std::array<double, 2>{-18.0, 68.0});
    CHECK(s == std::array<float, 2>{70.0F, -8.0F});
}

/** @brief Swap to Accelerate, away and back at `width`, with `cblas` from the preset or the Adapter. */
void swapThereAndBack(cfg::IndexWidth width, std::optional<cfg::CblasSource> cblas = std::nullopt) {
    auto& table = DispatchTable::instance();
    auto accelerate = test::presetConfig("accelerate", width);
    if (cblas) { accelerate.cblas = *cblas; }

    REQUIRE(table.swap(fixture(width)).has_value());
    const double fake = ddot(width);
    REQUIRE(fake != 14.0);

    REQUIRE(table.swap(accelerate).has_value());
    CHECK(table.routeOf("cblas_zdotc_sub", width)->route == (cblas ? Route::Adapter : Route::Native));
    CHECK(table.routeOf("LAPACKE_dgesv", width)->route == Route::Adapter);
    checkAccelerate(width);

    REQUIRE(table.swap(fixture(width)).has_value());
    CHECK(ddot(width) == fake);

    REQUIRE(table.swap(accelerate).has_value());
    checkAccelerate(width);
}

} // namespace

TEST_CASE("Accelerate serves a product, a solve and complex dots, and Swaps away and back", "[accelerate][swap]") {
    SECTION("LP64") { swapThereAndBack(LP64); }
    SECTION("ILP64") { swapThereAndBack(ILP64); }
}

TEST_CASE("Accelerate's Fortran COMPLEX results come back correct through the CBLAS Adapter", "[accelerate][adapter_route]") {
    SECTION("LP64") { swapThereAndBack(LP64, cfg::CblasSource::Adapter); }
    SECTION("ILP64") { swapThereAndBack(ILP64, cfg::CblasSource::Adapter); }
}

TEST_CASE("One Accelerate load serves both widths at once", "[accelerate][swap]") {
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(test::presetConfig("accelerate", LP64)).has_value());
    REQUIRE(table.swap(test::presetConfig("accelerate", ILP64)).has_value());
    checkAccelerate(LP64);
    checkAccelerate(ILP64);
}
