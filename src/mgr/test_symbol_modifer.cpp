// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_symbol_modifer.cpp
 * @brief Tests of Symbol mangling (symbol_modifer.hpp): the names each
 *        provider word resolves to, and the load candidates a Provider spec
 *        gives.
 */
#include <catch2/catch_test_macros.hpp>
#include <filesystem>

#include "provider_config.hpp"
#include "registry.hpp"
#include "symbol_modifer.hpp"
#include "test_presets.hpp"

using namespace blasius;
namespace cfg = blasius::config;

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;

// Provider words resolve to the generated presets (presets/providers.toml);
// these pin the mangling a word gives on Linux x86_64, whatever the host.
static cfg::ProviderConfig presetConfig(std::string_view word, cfg::IndexWidth width) {
    return blasius::test::presetConfig(word, width, {}, blasius::presets::Platform::LinuxX8664);
}

TEST_CASE("mangleSymbol applies the conventions a provider word resolves to", "[symbol_modifer]") {
    SECTION("scipy-openblas, LP64: scipy_ prefix") {
        const auto c = presetConfig("scipy-openblas", LP64);
        REQUIRE(std::filesystem::path{c.lib_path}.filename() == "libscipy_openblas.so"); // found in the binding dir
        REQUIRE(mangleSymbol("cblas_dgemm", c) == "scipy_cblas_dgemm");
        REQUIRE(mangleFortranSymbol("dgemm", c) == "scipy_dgemm_");
        REQUIRE(c.provider == "scipy-openblas");
    }

    SECTION("scipy-openblas, ILP64: scipy_ prefix + 64_ suffix") {
        const auto c = presetConfig("scipy-openblas", ILP64);
        REQUIRE(std::filesystem::path{c.lib_path}.filename() == "libscipy_openblas64_.so");
        REQUIRE(mangleSymbol("cblas_dgemm", c) == "scipy_cblas_dgemm64_");
        REQUIRE(mangleFortranSymbol("dgemm", c) == "scipy_dgemm_64_");
        REQUIRE(c.index_width == ILP64);
    }

    SECTION("Shipped baseline: blasius_lp64_ / blasius_ilp64_ prefixes") {
        const auto lp = providers::shippedBaselineIn("/x", LP64);
        const auto ilp = providers::shippedBaselineIn("/x", ILP64);
        if (lp.empty() || ilp.empty()) { SKIP("this build has no Shipped baseline"); }
        REQUIRE(mangleSymbol("cblas_dgemm", lp.front()) == "blasius_lp64_cblas_dgemm");
        REQUIRE(mangleFortranSymbol("dgemm", lp.front()) == "blasius_lp64_dgemm_");
        REQUIRE(mangleSymbol("LAPACKE_dgesv", ilp.front()) == "blasius_ilp64_LAPACKE_dgesv");
        REQUIRE(mangleFortranSymbol("dgemm", ilp.front()) == "blasius_ilp64_dgemm_");
        REQUIRE(ilp.front().index_width == ILP64);
    }

    SECTION("netlib reference: unmangled") {
        const auto c = presetConfig("netlib", LP64);
        REQUIRE(mangleSymbol("cblas_dgemm", c) == "cblas_dgemm");
        REQUIRE(mangleFortranSymbol("dgemm", c) == "dgemm_");
    }

    SECTION("netlib ILP64 (LAPACK 3.12 '64' API): _64 suffix on C symbols") {
        const auto c = presetConfig("netlib", ILP64);
        REQUIRE(mangleSymbol("cblas_dgemm", c) == "cblas_dgemm_64");
    }

    SECTION("oneMKL: unmangled LP64, `_64` ILP64 API, with its prime hook") {
        REQUIRE(mangleSymbol("cblas_dgemm", presetConfig("mkl", LP64)) == "cblas_dgemm");
        REQUIRE(mangleSymbol("cblas_dgemm", presetConfig("mkl", ILP64)) == "cblas_dgemm_64");
        // The hook comes from the facts of the platform this runs on.
        const auto host = cfg::hostPlatform();
        if (host && presets::find_facts(presets::Provider::Mkl, *host) != nullptr) {
            REQUIRE(presetConfig("mkl", LP64).prime == presets::PrimeHook::CblasDdotN1);
        }
    }
}

TEST_CASE("Load candidates follow the spec: stated mangling wins, a path is one candidate", "[symbol_modifer][candidates]") {
    cfg::provider_choice choice;
    choice.from_default_search = false;
    choice.stated.path = "/opt/lib/libfoo.so";
    choice.stated.prefix = "foo_";
    choice.effective = choice.stated;
    const auto c = providers::candidatesFor(choice, ILP64);
    REQUIRE(c.size() == 1);
    REQUIRE(c.front().lib_path == "/opt/lib/libfoo.so");
    REQUIRE(c.front().prefix == "foo_");
    REQUIRE(c.front().suffix.empty());
    REQUIRE(c.front().index_width == ILP64);
    REQUIRE(c.front().provider.empty()); // no preset for a path

    // Nothing stated (the Default search) and `auto` give no candidate.
    REQUIRE(providers::candidatesFor(cfg::provider_choice{}, LP64).empty());
}
