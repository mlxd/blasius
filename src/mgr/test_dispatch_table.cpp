// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_dispatch_table.cpp
 * @brief Tests of the dense DispatchTable (dispatch_table.hpp): resolution,
 *        Default search, environment names, Swap and introspection, through
 *        private tables and through the exported stubs.
 */
// The tests spell their 64-bit indices `long long`.
#define BLASIUS_INT64 long long
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>

#include "blasius/blasius.h"
#include "dispatch_table.hpp"
#include "test_helpers.hpp"
#include "test_presets.hpp"

using namespace blasius;
namespace cfg = blasius::config;

// Path to the fixture provider library, injected by CMake.
#ifndef TEST_PROVIDER_LIB
#error "TEST_PROVIDER_LIB must be defined to the fixture library path"
#endif

using ddot32_t = double(const int, const double*, const int, const double*, const int);
using ddot64_t = double(const long long, const double*, const long long, const double*, const long long);
using dgemm32_t = void(const int, const int, const int, const int, const int, const int, const double, const double*, const int,
                       const double*, const int, const double, double*, const int);

namespace {
cfg::ProviderConfig fixture32() {
    auto c = blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, TEST_PROVIDER_LIB);
    return c;
}
cfg::ProviderConfig fixture64() {
    auto c = blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::ILP64, TEST_PROVIDER_LIB);
    return c;
}
} // namespace

TEST_CASE("DispatchTable resolves and dispatches provider symbols", "[dispatch_table]") {
    DispatchTable table;

    SECTION("LP64 slot: cblas_ddot end-to-end") {
        REQUIRE(table.loadProvider(fixture32()).has_value());
        REQUIRE(table.hasProvider(cfg::IndexWidth::LP64));
        REQUIRE_FALSE(table.hasProvider(cfg::IndexWidth::ILP64));

        auto* ddot = table.lookup("cblas_ddot", cfg::IndexWidth::LP64).as<ddot32_t>();
        REQUIRE(ddot != nullptr);

        const std::array<double, 3> x{1.0, 2.0, 3.0};
        const std::array<double, 3> y{4.0, 5.0, 6.0};
        REQUIRE(ddot(3, x.data(), 1, y.data(), 1) == 32.0);
    }

    SECTION("ILP64 slot resolves the 64_-suffixed symbol") {
        REQUIRE(table.loadProvider(fixture64()).has_value());
        auto* ddot = table.lookup("cblas_ddot", cfg::IndexWidth::ILP64).as<ddot64_t>();
        REQUIRE(ddot != nullptr);

        const std::array<double, 2> x{1.5, 2.0};
        const std::array<double, 2> y{2.0, 4.0};
        REQUIRE(ddot(2LL, x.data(), 1LL, y.data(), 1LL) == 11.0);
    }

    SECTION("Both slots live simultaneously") {
        REQUIRE(table.loadProvider(fixture32()).has_value());
        REQUIRE(table.loadProvider(fixture64()).has_value());
        REQUIRE(table.lookup("cblas_ddot", cfg::IndexWidth::LP64).fn != nullptr);
        REQUIRE(table.lookup("cblas_ddot", cfg::IndexWidth::ILP64).fn != nullptr);
    }

    SECTION("cblas_dgemm end-to-end (Epic 1 acceptance)") {
        REQUIRE(table.loadProvider(fixture32()).has_value());
        auto* dgemm = table.lookup("cblas_dgemm", cfg::IndexWidth::LP64).as<dgemm32_t>();
        REQUIRE(dgemm != nullptr);

        // Row-major 2x2 * 2x2, alpha=1, beta=0.
        const std::array<double, 4> a{1.0, 2.0, 3.0, 4.0};
        const std::array<double, 4> b{5.0, 6.0, 7.0, 8.0};
        std::array<double, 4> c{};
        dgemm(101 /*RowMajor*/, 111 /*NoTrans*/, 111, 2, 2, 2, 1.0, a.data(), 2, b.data(), 2, 0.0, c.data(), 2);

        REQUIRE(c == std::array<double, 4>{19.0, 22.0, 43.0, 50.0});
    }

    SECTION("Missing symbol resolves to nullptr") {
        REQUIRE(table.loadProvider(fixture32()).has_value());
        REQUIRE(table.lookup("cblas_no_such_routine", cfg::IndexWidth::LP64).fn == nullptr);
    }

    SECTION("Missing library fails to load") {
        auto c = fixture32();
        c.lib_path = "libblasius_no_such_provider.so";
        REQUIRE(toStatus(table.loadProvider(c)) == Status::LibraryNotFound);
        REQUIRE_FALSE(table.hasProvider(cfg::IndexWidth::LP64));
    }

    SECTION("reset() tears down all slots") {
        REQUIRE(table.loadProvider(fixture32()).has_value());
        table.reset();
        REQUIRE_FALSE(table.hasProvider(cfg::IndexWidth::LP64));
        // First use resolves again, to the Swap that was recorded as an Application override.
        REQUIRE(table.lookup("cblas_ddot", cfg::IndexWidth::LP64).fn != nullptr);
    }
}

#ifndef _WIN32
TEST_CASE("Default search only settles for a provider that responds", "[dispatch_table][default]") {
    // A library that opens is not necessarily the library that was meant. Point
    // the search at the fixture under a prefix it does not use: dlopen succeeds
    // and every symbol lookup then fails. Accepting it would occupy the slot and
    // turn the first dispatched call into an abort, with no fallback.
    blasius::test::setEnv("BLASIUS_BLAS_LIB", TEST_PROVIDER_LIB);
    blasius::test::setEnv("BLASIUS_BLAS_PREFIX", "no_such_prefix_");
    blasius::test::setEnv("BLASIUS_INDEX_WIDTH", "lp64");

    DispatchTable table;
    const auto status = toStatus(table.loadDefaultProvider(cfg::IndexWidth::LP64));

    // Either nothing loadable was found, or whatever was chosen actually
    // answers — never the broken configuration above.
    if (ok(status)) {
        REQUIRE(table.lookup("cblas_ddot", cfg::IndexWidth::LP64).fn != nullptr);
    } else {
        REQUIRE_FALSE(table.hasProvider(cfg::IndexWidth::LP64));
    }

    // Positive control: with the prefix the fixture does use, it is accepted.
    blasius::test::setEnv("BLASIUS_BLAS_PREFIX", "scipy_");
    DispatchTable good;
    REQUIRE(good.loadDefaultProvider(cfg::IndexWidth::LP64).has_value());
    REQUIRE(good.lookup("cblas_ddot", cfg::IndexWidth::LP64).fn != nullptr);

    blasius::test::unsetEnv("BLASIUS_BLAS_LIB");
    blasius::test::unsetEnv("BLASIUS_BLAS_PREFIX");
    blasius::test::unsetEnv("BLASIUS_INDEX_WIDTH");
}

TEST_CASE("Old env names configure the first stub call end to end", "[dispatch_table][hybrid][aliases]") {
    // Configure the global instance via the environment, as a consumer would.
    blasius::test::setEnv("BLASIUS_BLAS_LIB", TEST_PROVIDER_LIB);
    blasius::test::setEnv("BLASIUS_BLAS_PREFIX", "scipy_");
    blasius::test::setEnv("BLASIUS_BLAS_SUFFIX", "");
    blasius::test::setEnv("BLASIUS_INDEX_WIDTH", "lp64");

    DispatchTable::instance().reset();
    // The deprecated names reach the resolver as aliases of BLASIUS_DENSE_PROVIDER
    // and BLASIUS_DEFAULT_WIDTH; nothing is loaded by hand.

    // This call goes through the weak cblas_ddot stub in cblas_stubs.cpp.
    const std::array<double, 3> x{1.0, 2.0, 3.0};
    const std::array<double, 3> y{4.0, 5.0, 6.0};
    REQUIRE(cblas_ddot(3, x.data(), 1, y.data(), 1) == 32.0);

    blasius::test::unsetEnv("BLASIUS_BLAS_LIB");
    blasius::test::unsetEnv("BLASIUS_BLAS_PREFIX");
    blasius::test::unsetEnv("BLASIUS_BLAS_SUFFIX");
    blasius::test::unsetEnv("BLASIUS_INDEX_WIDTH");
    DispatchTable::instance().reset();
}
#endif
