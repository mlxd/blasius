// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_lapacke.cpp
 * @brief LAPACKE calls dispatch through the exported weak stubs to the Active
 *        provider, as a Consumer's calls do.
 */
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

// The tests spell their 64-bit indices `long long`.
#define BLASIUS_INT64 long long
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

void useFixtureProvider() {
    auto& table = DispatchTable::instance();
    table.reset();
    REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, TEST_PROVIDER_LIB)).has_value());
    REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::ILP64, TEST_PROVIDER_LIB)).has_value());
}
} // namespace

TEST_CASE("LAPACKE dispatch through weak stubs", "[lapacke][correctness]") {
    useFixtureProvider();

    SECTION("LAPACKE_dgesv (LP64) solves a 2x2 system") {
        // [[2,1],[1,3]] x = [3,5]  ->  x = [0.8, 1.4]
        std::array<double, 4> a{2.0, 1.0, 1.0, 3.0};
        std::array<double, 2> b{3.0, 5.0};
        std::array<int, 2> ipiv{};
        const int info = LAPACKE_dgesv(kRowMajor, 2, 1, a.data(), 2, ipiv.data(), b.data(), 1);
        REQUIRE(info == 0);
        REQUIRE_THAT(b[0], WithinAbs(0.8, 1e-12));
        REQUIRE_THAT(b[1], WithinAbs(1.4, 1e-12));
    }

    SECTION("LAPACKE_dgesv_64 (ILP64) solves the same system") {
        std::array<double, 4> a{2.0, 1.0, 1.0, 3.0};
        std::array<double, 2> b{3.0, 5.0};
        std::array<long long, 2> ipiv{};
        const long long info = LAPACKE_dgesv_64(kRowMajor, 2LL, 1LL, a.data(), 2LL, ipiv.data(), b.data(), 1LL);
        REQUIRE(info == 0);
        REQUIRE_THAT(b[0], WithinAbs(0.8, 1e-12));
        REQUIRE_THAT(b[1], WithinAbs(1.4, 1e-12));
    }

    SECTION("Singular matrix reports LAPACK info convention") {
        std::array<double, 4> a{1.0, 2.0, 2.0, 4.0}; // rank 1
        std::array<double, 2> b{1.0, 2.0};
        std::array<int, 2> ipiv{};
        const int info = LAPACKE_dgesv(kRowMajor, 2, 1, a.data(), 2, ipiv.data(), b.data(), 1);
        REQUIRE(info > 0);
    }

    SECTION("Middle-level _work interface resolves") {
        auto* fn = DispatchTable::instance().lookup("LAPACKE_dgesv_work", cfg::IndexWidth::LP64).fn;
        REQUIRE(fn != nullptr);
    }

    DispatchTable::instance().reset();
}
