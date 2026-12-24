// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_thread_control.cpp
 * @brief Thread control through the dispatch table and the C endpoints
 *        (blasius_set_num_threads, blasius_get_num_threads): detection of
 *        each provider's control API and the count it reports.
 */
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>

#include "blasius/blasius_status.h"
#include "dispatch_table.hpp"
#include "test_presets.hpp"

using namespace blasius;
namespace cfg = blasius::config;

#ifndef TEST_PROVIDER_LIB
#error "TEST_PROVIDER_LIB must be defined to the fixture library path"
#endif
#ifndef TEST_PROVIDER_OPENMP_LIB
#error "TEST_PROVIDER_OPENMP_LIB must be defined to the OpenMP fixture library path"
#endif

// The C endpoints (blasius/blasius.h declares them with the rest of the dispatched surface).
extern "C" {
blasius_status blasius_set_num_threads(int num_threads);
int blasius_get_num_threads(void);
}

TEST_CASE("Thread control through the dispatch table", "[thread_control]") {
    DispatchTable table;

    SECTION("OpenBLAS-family control symbols are detected (both widths)") {
        REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, TEST_PROVIDER_LIB)).has_value());
        REQUIRE(table.threadControlKind(cfg::IndexWidth::LP64) == ThreadControlKind::OpenBLAS);

        REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::ILP64, TEST_PROVIDER_LIB)).has_value());
        REQUIRE(table.threadControlKind(cfg::IndexWidth::ILP64) == ThreadControlKind::OpenBLAS);
    }

    SECTION("set/get roundtrip") {
        REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, TEST_PROVIDER_LIB)).has_value());
        REQUIRE(table.setNumThreads(2, cfg::IndexWidth::LP64).has_value());
        REQUIRE(table.providerNumThreads(cfg::IndexWidth::LP64) == 2);
        REQUIRE(table.setNumThreads(7, cfg::IndexWidth::LP64).has_value());
        REQUIRE(table.providerNumThreads(cfg::IndexWidth::LP64) == 7);
    }

    SECTION("Count requested before load is applied on load") {
        REQUIRE(table.setNumThreads(5).has_value()); // recorded; nothing loaded yet
        REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, TEST_PROVIDER_LIB)).has_value());
        REQUIRE(table.providerNumThreads(cfg::IndexWidth::LP64) == 5);
    }

    SECTION("Single endpoint drives all loaded widths") {
        REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, TEST_PROVIDER_LIB)).has_value());
        REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::ILP64, TEST_PROVIDER_LIB)).has_value());
        REQUIRE(table.setNumThreads(3).has_value());
        // The fixture shares control state between widths, as a real provider
        // loaded once into the process would.
        REQUIRE(table.providerNumThreads(cfg::IndexWidth::LP64) == 3);
        REQUIRE(table.providerNumThreads(cfg::IndexWidth::ILP64) == 3);
    }

    SECTION("OpenMP-built OpenBLAS is driven through the OpenMP API") {
        // This fixture's openblas_set_num_threads is inert and its getter
        // always answers 16, as in a real OpenMP build; only the OpenMP pair
        // carries the true count. Binding the OpenBLAS family here would look
        // successful and do nothing, so the assertions below are what
        // distinguishes the two outcomes.
        REQUIRE(
            table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, TEST_PROVIDER_OPENMP_LIB)).has_value());
        REQUIRE(table.threadControlKind(cfg::IndexWidth::LP64) == ThreadControlKind::OpenMP);
        REQUIRE(table.setNumThreads(3, cfg::IndexWidth::LP64).has_value());
        REQUIRE(table.providerNumThreads(cfg::IndexWidth::LP64) == 3);

        REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::ILP64, TEST_PROVIDER_OPENMP_LIB))
                    .has_value());
        REQUIRE(table.threadControlKind(cfg::IndexWidth::ILP64) == ThreadControlKind::OpenMP);

        // The pthreads fixture is unaffected: there the OpenBLAS API is the
        // correct one and stays selected.
        REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, TEST_PROVIDER_LIB)).has_value());
        REQUIRE(table.threadControlKind(cfg::IndexWidth::LP64) == ThreadControlKind::OpenBLAS);
    }

    SECTION("Provider without control symbols detects as None") {
        // The fixture's alt_ surface answers cblas_ddot (so the Swap's
        // responds check passes) but has no alt_openblas_* control pair.
        REQUIRE(table.loadProvider(cfg::ProviderConfig{TEST_PROVIDER_LIB, "alt_", "", cfg::IndexWidth::LP64}).has_value());
        REQUIRE(table.threadControlKind(cfg::IndexWidth::LP64) == ThreadControlKind::None);
        REQUIRE(toStatus(table.setNumThreads(2, cfg::IndexWidth::LP64)) == Status::SymbolNotFound);
        REQUIRE(table.providerNumThreads(cfg::IndexWidth::LP64) == 1);
    }

    SECTION("No provider loaded") {
        REQUIRE(table.threadControlKind(cfg::IndexWidth::LP64) == ThreadControlKind::Unknown);
        REQUIRE(toStatus(table.setNumThreads(2, cfg::IndexWidth::LP64)) == Status::NoProvider);
        REQUIRE(table.providerNumThreads(cfg::IndexWidth::LP64) == 0);
    }
}

TEST_CASE("C thread-control endpoints", "[thread_control][capi]") {
    // Preload the fixture into the global instance so the endpoints do not
    // fall back to a real system BLAS.
    auto& table = DispatchTable::instance();
    table.reset();
    REQUIRE(table.loadProvider(blasius::test::presetConfig("scipy-openblas", cfg::IndexWidth::LP64, TEST_PROVIDER_LIB)).has_value());

    REQUIRE(blasius_set_num_threads(6) == BLASIUS_STATUS_OK);
    REQUIRE(blasius_get_num_threads() == 6);

    table.reset();
}
