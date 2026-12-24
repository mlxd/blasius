// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_public_header.cpp
 * @brief Consumer-view smoke test: the public header must declare the full surface consistently
 *        with the weak stubs the library exports, and calls made through those declarations must
 *        dispatch.
 */
#include <array>
#include <catch2/catch_test_macros.hpp>

#include "blasius/blasius.h"
#include "dispatch_table.hpp"
#include "test_presets.hpp"

#ifndef TEST_PROVIDER_LIB
#error "TEST_PROVIDER_LIB must be defined to the fixture library path"
#endif

TEST_CASE("Public header declarations dispatch correctly", "[public_header]") {
    namespace cfg = blasius::config;
    auto& table = blasius::DispatchTable::instance();
    table.reset();
    REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, TEST_PROVIDER_LIB)).has_value());
    REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::ILP64, TEST_PROVIDER_LIB)).has_value());

    SECTION("CBLAS via blasius.h declarations") {
        const std::array<double, 3> x{1.0, 2.0, 3.0};
        const std::array<double, 3> y{4.0, 5.0, 6.0};
        REQUIRE(cblas_ddot(3, x.data(), 1, y.data(), 1) == 32.0);
        REQUIRE(cblas_ddot_64(3LL, x.data(), 1LL, y.data(), 1LL) == 32.0);
    }

    SECTION("LAPACKE via blasius.h declarations") {
        std::array<double, 4> a{2.0, 1.0, 1.0, 3.0};
        std::array<double, 2> b{3.0, 5.0};
        std::array<int, 2> ipiv{};
        REQUIRE(LAPACKE_dgesv(101, 2, 1, a.data(), 2, ipiv.data(), b.data(), 1) == 0);
    }

    SECTION("Thread endpoints via blasius.h declarations") {
        blasius_set_num_threads(3);
        REQUIRE(blasius_get_num_threads() == 3);
    }

    table.reset();
}
