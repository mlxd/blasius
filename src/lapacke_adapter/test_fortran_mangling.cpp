// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_fortran_mangling.cpp
 * @brief Fortran symbol mangling: the name a provider's Fortran routine is
 *        exported under.
 *
 * The Fortran Adapters find a provider's routines by mangled name (`dgetrf_`,
 * scipy-openblas's `scipy_dgetrf_`, Accelerate's `$NEWLAPACK` suffix). A wrong
 * rule makes every routine a Gap, so each preset's rule is checked here against
 * the names its library exports.
 */
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <string_view>
#include <utility>

#include "fortran_mangling.hpp"
#include "provider_config.hpp"
#include "test_presets.hpp"

namespace cfg = blasius::config;
constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;

// The Linux x86_64 presets, whatever the host: macOS has no ILP64 netlib one.
static cfg::ProviderConfig presetConfig(std::string_view word, cfg::IndexWidth width, std::string lib_path = {}) {
    return blasius::test::presetConfig(word, width, std::move(lib_path), blasius::presets::Platform::LinuxX8664);
}

TEST_CASE("Fortran mangling: plain trailing underscore", "[lapacke_adapter][mangling]") {
    CHECK(cfg::FortranMangling{}.mangle("dgetrf") == "dgetrf_");
    CHECK(cfg::fortranMangling(presetConfig("openblas", LP64)).mangle("dgetrf") == "dgetrf_");
    CHECK(cfg::fortranMangling(presetConfig("netlib", LP64)).mangle("zheev") == "zheev_");
}

TEST_CASE("Fortran mangling: scipy-openblas, derived from the C rule", "[lapacke_adapter][mangling]") {
    CHECK(cfg::fortranMangling(presetConfig("scipy-openblas", ILP64)).mangle("dgetrf") == "scipy_dgetrf_64_");
    CHECK(cfg::fortranMangling(presetConfig("scipy-openblas", LP64)).mangle("dgetrf") == "scipy_dgetrf_");
    // The C rule keeps its own placement (suffix straight after the name).
    CHECK(cfg::fortranMangling(presetConfig("scipy-openblas", ILP64)) == cfg::FortranMangling::fromCRule("scipy_", "64_"));
}

TEST_CASE("Fortran mangling: Accelerate $NEWLAPACK", "[lapacke_adapter][mangling]") {
    const auto lp64 = cfg::FortranMangling::accelerate(false);
    const auto ilp64 = cfg::FortranMangling::accelerate(true);
    CHECK(lp64.mangle("dgetrf") == "dgetrf$NEWLAPACK");
    CHECK(ilp64.mangle("dgetrf") == "dgetrf$NEWLAPACK$ILP64");

    // Set on a provider, it overrides the C-derived rule without touching the
    // C mangling.
    auto accel = presetConfig("netlib", LP64, "/System/Library/Frameworks/Accelerate.framework/Accelerate");
    accel.fortran = lp64;
    CHECK(cfg::fortranMangling(accel).mangle("zheev") == "zheev$NEWLAPACK");
    CHECK(accel.prefix.empty());
    CHECK(accel.suffix.empty());
}

TEST_CASE("Fortran mangling: a provider word takes the generated facts' rule", "[lapacke_adapter][mangling]") {
    // The C prefix/suffix placement for the wheels and a plain trailing
    // underscore elsewhere; netlib's ILP64 API is `dgemm_64_` beside a C
    // `cblas_dgemm_64`, not the C-derived `dgemm__64`.
    CHECK(cfg::fortranMangling(presetConfig("scipy-openblas", LP64)).mangle("dgemm") == "scipy_dgemm_");
    CHECK(cfg::fortranMangling(presetConfig("scipy-openblas", ILP64)).mangle("dgemm") == "scipy_dgemm_64_");
    CHECK(cfg::fortranMangling(presetConfig("openblas", LP64)).mangle("dgemm") == "dgemm_");
    CHECK(cfg::fortranMangling(presetConfig("netlib", LP64)).mangle("dgemm") == "dgemm_");
    CHECK(cfg::fortranMangling(presetConfig("netlib", ILP64)).mangle("dgemm") == "dgemm_64_");
    CHECK(cfg::fortranMangling(presetConfig("mkl", LP64)).mangle("dgemm") == "dgemm_");
}
