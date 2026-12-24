// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_consumer_scan.cpp
 * @brief The read-only Consumer scan runs at Swap prepare and is skipped when
 *        no object has been loaded or unloaded since the last one. Counted
 *        with detail::consumerScanCount().
 *
 * The fake Consumers and the swapped_with_bypass status are tested
 * against the real libblasius in tests/bypass/.
 */
#include <catch2/catch_test_macros.hpp>
#include <dlfcn.h>
#include <string>
#include <string_view>

#include "consumer_scan.hpp"
#include "dispatch_table.hpp"

using namespace blasius;
namespace cfg = blasius::config;

#if !defined(SWAP_PROVIDER_A) || !defined(SWAP_PROVIDER_B) || !defined(TEST_PROVIDER_LIB)
#error "SWAP_PROVIDER_A, SWAP_PROVIDER_B and TEST_PROVIDER_LIB must name fixture libraries"
#endif

namespace {

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;

cfg::ProviderConfig fixture(int tag, cfg::IndexWidth width) {
    return {
        .lib_path = tag == 1 ? SWAP_PROVIDER_A : SWAP_PROVIDER_B,
        .prefix = "fx_",
        .suffix = width == ILP64 ? "64_" : "",
        .index_width = width,
    };
}

} // namespace

TEST_CASE("A Swap rescans only after an object was loaded or unloaded", "[bypass][swap]") {
    DispatchTable table;

    // Both fixtures mapped and prepared: from here on a Swap between them maps nothing.
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.swap(fixture(2, LP64)).has_value());
    const auto settled = detail::consumerScanCount();

    SECTION("a second Swap with nothing loaded in between does not rescan") {
        REQUIRE(table.swap(fixture(1, LP64)).has_value());
        REQUIRE(table.swap(fixture(2, LP64)).has_value());
        CHECK(detail::consumerScanCount() == settled);
        // The other width shares the scan: its Swap to a provider already
        // mapped (the same file) loads nothing either.
        REQUIRE(table.swap(fixture(1, ILP64)).has_value());
        CHECK(detail::consumerScanCount() == settled);
        // The test executable is no Consumer: nothing Bypasses.
        CHECK(table.slotInfo(LP64).bypasses.empty());
    }

    SECTION("a dlopen in between rescans once, and so does a dlclose") {
        void* h = dlopen(TEST_PROVIDER_LIB, RTLD_NOW | RTLD_LOCAL);
        REQUIRE(h != nullptr);
        REQUIRE(table.swap(fixture(1, LP64)).has_value());
        CHECK(detail::consumerScanCount() == settled + 1);
        REQUIRE(table.swap(fixture(2, LP64)).has_value());
        CHECK(detail::consumerScanCount() == settled + 1);

        REQUIRE(dlclose(h) == 0);
        REQUIRE(table.swap(fixture(1, LP64)).has_value());
        CHECK(detail::consumerScanCount() == settled + 2);
        REQUIRE(table.swap(fixture(2, LP64)).has_value());
        CHECK(detail::consumerScanCount() == settled + 2);
    }

    SECTION("first-use resolution scans through the same path") {
        void* h = dlopen(TEST_PROVIDER_LIB, RTLD_NOW | RTLD_LOCAL);
        REQUIRE(h != nullptr);
        // A table whose environment names fixture A, and nothing else.
        cfg::resolver_options o;
        o.getenv_fn = [](const char* name) -> const char* {
            return std::string_view{name} == "BLASIUS_DENSE_LP64_PROVIDER" ? SWAP_PROVIDER_A ",prefix=fx_" : nullptr;
        };
        o.read_file = [](const std::string&, std::string&) { return false; };
        DispatchTable fresh(o);
        CHECK(fresh.loadDefaultProvider(LP64).has_value());
        CHECK(fresh.slotInfo(LP64).library_path == SWAP_PROVIDER_A);
        CHECK(detail::consumerScanCount() == settled + 1);
        REQUIRE(dlclose(h) == 0);
    }

    SECTION("the skip holds with no Swap at all") {
        const auto before = detail::bypassesAt(LP64);
        CHECK(before.empty());
        CHECK(detail::consumerScanCount() == settled);
    }
}
