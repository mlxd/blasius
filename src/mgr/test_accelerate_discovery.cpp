// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_accelerate_discovery.cpp
 * @brief macOS only: the word `accelerate` is discovered by probing the
 *        framework path with dlopen, never stat (ADR 0007), at both widths, and
 *        the Slot shows the framework path in introspection.
 */
#include <catch2/catch_test_macros.hpp>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

#include "dispatch_table.hpp"
#include "logging.hpp"

using namespace blasius;
namespace cfg = blasius::config;

TEST_CASE("macOS: accelerate is found at the framework path, probed with dlopen", "[discovery][accelerate]") {
    constexpr const char* kFramework = "/System/Library/Frameworks/Accelerate.framework/Accelerate";
    cfg::resolver_options opts;
    opts.getenv_fn = [](const char* name) -> const char* {
        return std::string_view{name} == "BLASIUS_DENSE_ALL_PROVIDER" ? "accelerate" : nullptr;
    };
    opts.read_file = [](const std::string&, std::string&) { return false; };
    opts.library_dir = [] { return std::string{}; };
    DispatchTable table{std::move(opts)};

    std::ostringstream captured;
    auto* old = std::cerr.rdbuf(captured.rdbuf());
    setLogLevel(LogLevel::Info);
    const auto lp = table.loadDefaultProvider(cfg::IndexWidth::LP64);
    const auto il = table.loadDefaultProvider(cfg::IndexWidth::ILP64);
    setLogLevel(LogLevel::Warning);
    std::cerr.rdbuf(old);

    REQUIRE(toStatus(lp) == Status::Ok);
    REQUIRE(toStatus(il) == Status::Ok);
    CHECK(table.slotInfo(cfg::IndexWidth::LP64).library_path == kFramework);
    CHECK(table.slotInfo(cfg::IndexWidth::ILP64).library_path == kFramework);
    CHECK(table.slotInfo(cfg::IndexWidth::LP64).suffix == "$NEWLAPACK");
    CHECK(table.slotInfo(cfg::IndexWidth::ILP64).suffix == "$NEWLAPACK$ILP64");
    CHECK(captured.str().find(std::string{"(accelerate, found through loader name "} + kFramework + ")") != std::string::npos);
}
