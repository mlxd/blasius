// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_provider_presets.cpp
 * @brief Spot-checks the generated provider presets against the measured provider facts
 *        (docs/findings/ for each provider) and the structured discovery data (ADR 0007).
 */
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <string_view>

#include "provider_presets.hpp"

using namespace blasius::presets;

namespace {

/** @brief The mangling rule from the generated header's comment. */
std::string c_name(const Mangling& m, std::string_view name) {
    return std::string{m.c_prefix} + std::string{name} + std::string{m.c_suffix};
}

std::string f_name(const Mangling& m, std::string_view name) {
    return std::string{m.f_prefix} + std::string{name} + (m.f_underscore ? "_" : "") + std::string{m.f_suffix};
}

const Artifact& artifact(Provider p, Platform plat, Width w, ArtifactKind k, std::size_t index = 0) {
    const Artifact* a = find_artifact(p, plat, w, k, index);
    REQUIRE(a != nullptr);
    return *a;
}

const ProviderFacts& facts(Provider p, Platform plat) {
    const ProviderFacts* f = find_facts(p, plat);
    REQUIRE(f != nullptr);
    return *f;
}

bool contains(std::span<const std::string_view> haystack, std::string_view needle) {
    return std::find(haystack.begin(), haystack.end(), needle) != haystack.end();
}

} // namespace

TEST_CASE("Accelerate: $NEWLAPACK families, lapacke=auto, macOS 15", "[presets]") {
    const auto& lp = artifact(Provider::Accelerate, Platform::MacosArm64, Width::Lp64, ArtifactKind::Shared);
    const auto& il = artifact(Provider::Accelerate, Platform::MacosArm64, Width::Ilp64, ArtifactKind::Shared);
    CHECK(c_name(lp.mangling, "cblas_dgemm") == "cblas_dgemm$NEWLAPACK");
    CHECK(c_name(il.mangling, "cblas_dgemm") == "cblas_dgemm$NEWLAPACK$ILP64");
    // New LAPACK drops the Fortran trailing underscore.
    CHECK(f_name(lp.mangling, "dgesv") == "dgesv$NEWLAPACK");
    CHECK(f_name(il.mangling, "dgesv") == "dgesv$NEWLAPACK$ILP64");

    const auto& f = facts(Provider::Accelerate, Platform::MacosArm64);
    CHECK(f.lapacke == Lapacke::Auto); // lands on the Adapter per routine
    CHECK(f.fortran_returns == FortranReturns::Intel);
    CHECK(f.thread_control == ThreadControl::Accelerate);
    CHECK(f.one_object_both_widths);
    CHECK_FALSE(f.same_names_both_widths);
    CHECK(f.mangled_header);
    CHECK(count_artifacts(Provider::Accelerate, Platform::MacosArm64, Width::Lp64, ArtifactKind::Static) == 0);

    const auto floor = std::find_if(std::begin(kFloors), std::end(kFloors), [](const Floor& fl) {
        return fl.provider == Provider::Accelerate && fl.platform == Platform::MacosArm64;
    });
    REQUIRE(floor != std::end(kFloors));
    CHECK(floor->component == "macos");
    CHECK(floor->version == "15.0");
}

TEST_CASE("AOCL: plain names in both widths, the same objects' names", "[presets]") {
    const auto& lp = artifact(Provider::Aocl, Platform::LinuxX8664, Width::Lp64, ArtifactKind::Shared);
    const auto& il = artifact(Provider::Aocl, Platform::LinuxX8664, Width::Ilp64, ArtifactKind::Shared);
    CHECK(c_name(lp.mangling, "cblas_dgemm") == "cblas_dgemm");
    CHECK(c_name(il.mangling, "cblas_dgemm") == "cblas_dgemm");
    CHECK(lp.subdir == "lib_LP64");
    CHECK(il.subdir == "lib_ILP64");

    const auto& f = facts(Provider::Aocl, Platform::LinuxX8664);
    CHECK(f.same_names_both_widths);
    CHECK_FALSE(f.one_object_both_widths);
    CHECK(f.thread_control == ThreadControl::Aocl);
    CHECK(f.lapacke == Lapacke::Native);
    CHECK(f.openmp_family == OpenMpFamily::Gnu);
    // $AOCL_ROOT first, then AMD's install trees, gcc before aocc (ADR 0007).
    REQUIRE(f.discovery.size() == 5);
    CHECK(f.discovery[0].kind == LocationKind::Env);
    CHECK(f.discovery[0].name == "AOCL_ROOT");
    CHECK(f.discovery[1].path == "/opt/AMD/aocl/aocl-linux-gcc-*/gcc/{threading}");
    CHECK(f.discovery[2].path == "/opt/AMD/aocl/aocl-linux-aocc-*/aocc/{threading}");
    // Width by directory; MT by default, ST under threading=serial.
    CHECK(f.width_by == WidthBy::Directory);
    CHECK(f.threaded == "MT");
    CHECK(f.serial == "ST");
}

TEST_CASE("MKL: ILP64 is libmkl_rt with suffix _64, one object, prime hook", "[presets]") {
    const auto& lp = artifact(Provider::Mkl, Platform::LinuxX8664, Width::Lp64, ArtifactKind::Shared);
    const auto& il = artifact(Provider::Mkl, Platform::LinuxX8664, Width::Ilp64, ArtifactKind::Shared);
    CHECK(c_name(il.mangling, "cblas_dgemm") == "cblas_dgemm_64");
    CHECK(c_name(il.mangling, "LAPACKE_dgesv") == "LAPACKE_dgesv_64");
    CHECK(f_name(il.mangling, "dgemm") == "dgemm_64");
    CHECK(f_name(lp.mangling, "dgemm") == "dgemm_");
    CHECK(contains(il.files, "libmkl_rt.so.3"));
    // libmkl_rt.so* first: the PyPI wheel has no unversioned name.
    CHECK(il.files.front() == "libmkl_rt.so*");

    // Static ILP64 is unmangled.
    const auto& st = artifact(Provider::Mkl, Platform::LinuxX8664, Width::Ilp64, ArtifactKind::Static);
    CHECK(c_name(st.mangling, "cblas_dgemm") == "cblas_dgemm");

    const auto& f = facts(Provider::Mkl, Platform::LinuxX8664);
    CHECK(f.one_object_both_widths);
    CHECK_FALSE(f.same_names_both_widths);
    CHECK(f.prime == PrimeHook::CblasDdotN1);
    CHECK(f.openmp_family == OpenMpFamily::Intel);
    CHECK(f.thread_control == ThreadControl::Mkl);
    CHECK(f.width_by == WidthBy::Suffix);
    // $MKLROOT/lib (checked on the PyPI wheel), the lib dir the Python package
    // hands in, the oneAPI path (general knowledge, unverified), then the
    // loader names.
    REQUIRE(f.discovery.size() == 4);
    CHECK(f.discovery[0].kind == LocationKind::Env);
    CHECK(f.discovery[0].name == "MKLROOT");
    CHECK(f.discovery[0].path == "lib");
    CHECK_FALSE(f.discovery[0].unverified);
    CHECK(f.discovery[1].kind == LocationKind::Binding);
    CHECK(f.discovery[2].path == "/opt/intel/oneapi/mkl/latest/lib");
    CHECK(f.discovery[2].unverified);
    CHECK(f.discovery[3].kind == LocationKind::Loader);

    const auto floor = std::find_if(std::begin(kFloors), std::end(kFloors), [](const Floor& fl) { return fl.provider == Provider::Mkl; });
    REQUIRE(floor != std::end(kFloors));
    CHECK(floor->version == "2022.2.0");
    CHECK(floor->width == Width::Ilp64);
    CHECK(floor->artifact == ArtifactKind::Shared);

    // MKL is Linux x86_64 only.
    CHECK(find_facts(Provider::Mkl, Platform::MacosArm64) == nullptr);
}

TEST_CASE("scipy-openblas: scipy_ prefix, 64_ suffix, no archive, supported facts (cells excluded)", "[presets]") {
    const auto& lp = artifact(Provider::ScipyOpenblas, Platform::LinuxX8664, Width::Lp64, ArtifactKind::Shared);
    const auto& il = artifact(Provider::ScipyOpenblas, Platform::LinuxX8664, Width::Ilp64, ArtifactKind::Shared);
    CHECK(c_name(lp.mangling, "cblas_dgemm") == "scipy_cblas_dgemm");
    CHECK(c_name(il.mangling, "cblas_dgemm") == "scipy_cblas_dgemm64_");
    CHECK(f_name(il.mangling, "dgemm") == "scipy_dgemm_64_");
    CHECK(il.files.front() == "libscipy_openblas64_.so");

    for (auto plat : {Platform::LinuxX8664, Platform::LinuxAarch64, Platform::MacosArm64}) {
        CHECK(count_artifacts(Provider::ScipyOpenblas, plat, Width::Lp64, ArtifactKind::Static) == 0);
        CHECK(count_artifacts(Provider::ScipyOpenblas, plat, Width::Ilp64, ArtifactKind::Static) == 0);
    }
    const auto& f = facts(Provider::ScipyOpenblas, Platform::LinuxX8664);
    CHECK(f.support == Support::Supported);
    CHECK(f.mangled_header);
    CHECK(f.thread_control == ThreadControl::Openblas);
}

TEST_CASE("ArmPL: plain names, OpenMP family follows the platform", "[presets]") {
    const auto& il = artifact(Provider::Armpl, Platform::LinuxAarch64, Width::Ilp64, ArtifactKind::Shared);
    CHECK(c_name(il.mangling, "cblas_dgemm") == "cblas_dgemm");
    // Threaded _mp by default, the serial file under threading=serial.
    CHECK(il.files.front() == "libarmpl_ilp64{threading}.so");

    const auto& linux_facts = facts(Provider::Armpl, Platform::LinuxAarch64);
    CHECK(linux_facts.threaded == "_mp");
    CHECK(linux_facts.serial.empty());
    CHECK(linux_facts.width_by == WidthBy::File);
    REQUIRE(linux_facts.discovery.size() == 5);
    CHECK(linux_facts.discovery[0].name == "ARMPL_LIBRARIES");
    CHECK(linux_facts.discovery[1].name == "ARMPL_DIR");
    CHECK(linux_facts.discovery[3].path == "/opt/arm/armpl_*/lib");
    CHECK(linux_facts.discovery[4].kind == LocationKind::Loader);
    CHECK(linux_facts.openmp_family == OpenMpFamily::Gnu);
    CHECK(linux_facts.thread_control == ThreadControl::Openmp);
    CHECK(linux_facts.same_names_both_widths);
    CHECK(linux_facts.init == InitHook::None);
    CHECK(facts(Provider::Armpl, Platform::MacosArm64).openmp_family == OpenMpFamily::Llvm);
    // _mp has no DT_NEEDED on its runtime: preloaded everywhere; only macOS falls back to the serial file.
    CHECK(linux_facts.preload_runtime);
    CHECK_FALSE(linux_facts.serial_fallback);
    CHECK(facts(Provider::Armpl, Platform::MacosArm64).preload_runtime);
    CHECK(facts(Provider::Armpl, Platform::MacosArm64).serial_fallback);
    CHECK_FALSE(facts(Provider::Mkl, Platform::LinuxX8664).preload_runtime);
    CHECK(find_facts(Provider::Armpl, Platform::LinuxX8664) == nullptr);
}

TEST_CASE("Shipped baseline: blasius_lp64_ / blasius_ilp64_ presets, both widths always", "[presets]") {
    for (auto plat : {Platform::LinuxX8664, Platform::LinuxAarch64, Platform::MacosArm64, Platform::MacosX8664}) {
        const auto& lp = artifact(Provider::ShippedBaseline, plat, Width::Lp64, ArtifactKind::Shared);
        const auto& il = artifact(Provider::ShippedBaseline, plat, Width::Ilp64, ArtifactKind::Shared);
        CHECK(lp.mangling.c_prefix == "blasius_lp64_");
        CHECK(il.mangling.c_prefix == "blasius_ilp64_");
        CHECK(count_artifacts(Provider::ShippedBaseline, plat, Width::Lp64, ArtifactKind::Static) == 1);
    }
    const auto& f = facts(Provider::ShippedBaseline, Platform::LinuxX8664);
    CHECK(f.support == Support::Supported);
    CHECK_FALSE(f.same_names_both_widths);
}

TEST_CASE("OpenBLAS: plain ILP64 variant shares names with LP64, init hook", "[presets]") {
    CHECK(count_artifacts(Provider::Openblas, Platform::LinuxX8664, Width::Ilp64, ArtifactKind::Shared) == 2);
    const auto& suffixed = artifact(Provider::Openblas, Platform::LinuxX8664, Width::Ilp64, ArtifactKind::Shared, 0);
    const auto& plain = artifact(Provider::Openblas, Platform::LinuxX8664, Width::Ilp64, ArtifactKind::Shared, 1);
    CHECK(c_name(suffixed.mangling, "cblas_dgemm") == "cblas_dgemm64_");
    CHECK(c_name(plain.mangling, "cblas_dgemm") == "cblas_dgemm");
    const auto& f = facts(Provider::Openblas, Platform::LinuxX8664);
    CHECK(f.same_names_both_widths);
    CHECK(f.init == InitHook::GotoblasInit);
    CHECK(f.support == Support::Supported);
}

TEST_CASE("Netlib: the _64 API is cblas_dgemm_64 in C and dgemm_64_ in Fortran; unverified facts are listed", "[presets]") {
    const auto& il = artifact(Provider::Netlib, Platform::LinuxX8664, Width::Ilp64, ArtifactKind::Shared, 0);
    CHECK(c_name(il.mangling, "cblas_dgemm") == "cblas_dgemm_64");
    CHECK(f_name(il.mangling, "dgemm") == "dgemm_64_");
    const auto& f = facts(Provider::Netlib, Platform::LinuxX8664);
    CHECK(f.thread_control == ThreadControl::None);
    CHECK(contains(f.unverified, "lapacke"));
    CHECK(find_facts(Provider::Netlib, Platform::MacosArm64) == nullptr);
}

TEST_CASE("Every offered provider has a shared LP64 artifact on its platforms", "[presets]") {
    for (const auto& row : kFacts) {
        INFO(std::string{kProviders[static_cast<std::size_t>(row.provider)].id});
        CHECK(count_artifacts(row.provider, row.platform, Width::Lp64, ArtifactKind::Shared) >= 1);
        CHECK(kProviders[static_cast<std::size_t>(row.provider)].provider == row.provider);
        CHECK_FALSE(row.openmp_families.empty());
        CHECK_FALSE(row.ci_install.empty());
        if (row.support == Support::Pending) { CHECK_FALSE(row.support_reason.empty()); }
    }
}

TEST_CASE("Every offered provider says where discovery looks, with a source, loader last", "[presets][discovery]") {
    for (const auto& row : kFacts) {
        INFO(std::string{kProviders[static_cast<std::size_t>(row.provider)].id});
        REQUIRE_FALSE(row.discovery.empty());
        for (std::size_t i = 0; i < row.discovery.size(); ++i) {
            const auto& loc = row.discovery[i];
            CHECK_FALSE(loc.source.empty());
            if (loc.kind == LocationKind::Loader) { CHECK(i + 1 == row.discovery.size()); }
            if (loc.kind == LocationKind::Env) { CHECK_FALSE(loc.name.empty()); }
            if (loc.kind == LocationKind::Dir) { CHECK((loc.path.starts_with("/") || loc.path.starts_with("~/"))); }
        }
    }
    // scipy-openblas: only the lib dir the Python package hands in.
    const auto& scipy = facts(Provider::ScipyOpenblas, Platform::LinuxX8664);
    REQUIRE(scipy.discovery.size() == 1);
    CHECK(scipy.discovery[0].kind == LocationKind::Binding);
    // Accelerate: the framework path, probed with dlopen.
    const auto& acc = facts(Provider::Accelerate, Platform::MacosArm64);
    REQUIRE(acc.discovery.size() == 1);
    CHECK(acc.discovery[0].kind == LocationKind::Loader);
    CHECK(artifact(Provider::Accelerate, Platform::MacosArm64, Width::Lp64, ArtifactKind::Shared).files.front() ==
          "/System/Library/Frameworks/Accelerate.framework/Accelerate");
    // OpenBLAS on Linux: the run-time soname first.
    CHECK(artifact(Provider::Openblas, Platform::LinuxX8664, Width::Lp64, ArtifactKind::Shared).files.front() == "libopenblas.so.0");
}
