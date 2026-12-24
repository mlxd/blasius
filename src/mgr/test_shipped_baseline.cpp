// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_shipped_baseline.cpp
 * @brief The Shipped baseline as the end of Default search and the default Gap
 *        target (ADR 0006, 0007, 0008).
 *
 * The test executable has the baseline staged next to it in
 * `<exe dir>/blasius/` (blasius_stage_baseline), the layout dladdr
 * looks for next to libblasius, so these cases run the real location
 * logic and open the real `libblasius_openblas_<width>`.
 *
 * Under BLASIUS_BASELINE_LINK=embedded (BLASIUS_TEST_EMBEDDED_BASELINE)
 * the same cases run on the embedded baseline instead: linked into this
 * executable through blasius_objects and registered (ADR 0003), so it
 * is the `shipped-baseline` provider under static link, and no baseline
 * file exists or is opened.
 *
 * Cases that go through the weak stubs use the process-wide table, whose
 * filled entries live for the process, so each needs its own process:
 * ctest runs every case separately. The rest use a private DispatchTable.
 *
 * The `[threading]` cases check the threading variant the baseline was
 * built as (BLASIUS_BASELINE_THREADING): its facts, thread
 * control and OpenMP family refusal, and concurrent Consumer threads. They
 * pass for every variant; the opt-in `openmp`, `openmp-clang` and `serial`
 * presets run them on the other variants.
 *
 * Not here: a `BLASIUS_BASELINE_LINK=none` build and a moved install
 * tree. Those need a different library build, so they are
 * tests/package_check.cmake modes (package_none_*, package_installed_shared).
 */
// NOLINTBEGIN(bugprone-unchecked-optional-access): test assertions dereference the optional under test; the check does not model Catch2's REQUIRE
// NOLINTBEGIN(concurrency-mt-unsafe): the test sets and reads the process environment on the Catch2 thread, before the code under test reads it
#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <dlfcn.h>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "blasius/blasius.h"
#include "configuration.hpp"
#include "dispatch_table.hpp"
#include "provider_config.hpp"
#include "registry.hpp"
#include "shipped_baseline_build.hpp"
#include "sparse_slots.hpp"
#include "static_registry.hpp"
#ifdef __linux__
#include <link.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>

#include "test_presets.hpp"
#endif

using namespace blasius;
namespace cfg = blasius::config;
namespace fs = std::filesystem;

#ifndef GAP_ACTIVE_LIB
#error "GAP_ACTIVE_LIB must name the gap fixture library"
#endif

namespace {

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;

/** @brief A library that is not there. macOS takes it as a path only: its loader would search the working directory for a name. */
#ifdef __APPLE__
constexpr const char* kNoSuchLibrary = "/nonexistent/libblasius_no_such_provider.dylib";
#else
constexpr const char* kNoSuchLibrary = "libblasius_no_such_provider.so";
#endif

// The CBLAS enum values, spelled out so the fixture-free calls below need no
// provider header.
constexpr int kColMajor = 102;
constexpr int kNoTrans = 111;

// The whole environment a Default search reads; a test that checks the
// unconfigured path must start from none of it.
void clearProviderEnvironment() {
    for (const char* name : {"BLASIUS_BLAS_LIB", "BLASIUS_BLAS_PREFIX", "BLASIUS_BLAS_SUFFIX", "BLASIUS_INDEX_WIDTH"}) {
        unsetenv(name);
    }
}

/**
 * @brief Directory of the module holding this test, found the way the registry finds libblasius's.
 */
fs::path exeDir() {
    Dl_info info{};
    REQUIRE(dladdr(reinterpret_cast<const void*>(&exeDir), &info) != 0);
    return fs::weakly_canonical(fs::absolute(info.dli_fname)).parent_path();
}

std::string stem(const std::string& path) { return fs::path{path}.filename().string(); }

const char* baselineFile(cfg::IndexWidth width) { return width == ILP64 ? "libblasius_openblas_ilp64" : "libblasius_openblas_lp64"; }

bool startsWith(const std::string& text, const std::string& prefix) { return text.starts_with(prefix); }

#ifdef BLASIUS_TEST_EMBEDDED_BASELINE
constexpr bool kEmbedded = true;
#else
constexpr bool kEmbedded = false;
#endif

/**
 * @brief The Slot's provider name is the Shipped baseline of `width`: the file name, or, embedded,
 *        the registered name.
 */
bool isBaselineName(const std::string& provider_name, cfg::IndexWidth width) {
    if (kEmbedded) { return provider_name == "shipped-baseline"; }
    return startsWith(provider_name, baselineFile(width));
}

/**
 * @brief A provider's library path (routes, coverage) names the Shipped baseline of `width`: its
 *        file, or, embedded, the module it is registered from (one module holds both widths;
 *        isBaselineEntry tells them apart).
 */
bool isBaselinePath(const std::string& path, cfg::IndexWidth width) {
    if (kEmbedded) {
        const auto candidates = providers::baselineCandidates(width);
        return !candidates.empty() && path == candidates.front().lib_path;
    }
    return startsWith(stem(path), baselineFile(width));
}

/**
 * @brief `fn` is the Shipped baseline's own `routine` at `width`.
 *
 * Checked through the registered table, so only embedded (the widths share one module there).
 */
bool isBaselineEntry(void* fn, const char* routine, cfg::IndexWidth width) {
    if (!kEmbedded) { return true; }
    const auto candidates = providers::baselineCandidates(width);
    if (candidates.empty() || candidates.front().registered == nullptr) { return false; }
    const auto& c = candidates.front();
    return fn != nullptr && fn == c.registered->find(c.prefix + routine);
}

/**
 * @brief Introspection reports how the baseline was bound: static link when embedded, runtime load
 *        from its file otherwise.
 */
BindingMode baselineBinding() { return kEmbedded ? BindingMode::StaticLink : BindingMode::RuntimeLoad; }

/** @brief Base names of every module the process has loaded. */
std::vector<std::string> loadedModules() {
    std::vector<std::string> modules;
#ifdef __linux__
    dl_iterate_phdr(
        [](dl_phdr_info* info, std::size_t, void* out) {
            static_cast<std::vector<std::string>*>(out)->push_back(fs::path{info->dlpi_name}.filename().string());
            return 0;
        },
        &modules);
#elif defined(__APPLE__)
    // The cases here load on this thread only, so the image list holds still.
    for (std::uint32_t i = 0; i < _dyld_image_count(); ++i) {
        if (const char* name = _dyld_get_image_name(i)) { modules.push_back(fs::path{name}.filename().string()); }
    }
#endif
    return modules;
}

bool anyModuleContains(const std::string& needle) {
    return std::ranges::any_of(loadedModules(), [&needle](const std::string& m) { return m.find(needle) != std::string::npos; });
}

/** @brief A system or vendor library the Default search used to pick up. */
bool systemBlasLoaded() {
    return std::ranges::any_of(loadedModules(), [](const std::string& m) {
        const bool ours = m.find("blasius") != std::string::npos;
        return !ours &&
            (m.find("openblas") != std::string::npos || m.find("mkl") != std::string::npos || m.find("blis") != std::string::npos ||
             m.find("cblas") != std::string::npos);
    });
}

/** @brief C = A * B on 2x2 column-major matrices through `dgemm`, whichever width. */
template <class Int>
bool dgemmWorks(void* fn) {
    using Dgemm = void (*)(int, int, int, Int, Int, Int, double, const double*, Int, const double*, Int, double, double*, Int);
    const double a[4] = {1, 3, 2, 4}; // [[1,2],[3,4]]
    const double b[4] = {5, 7, 6, 8}; // [[5,6],[7,8]]
    double c[4] = {0, 0, 0, 0};
    reinterpret_cast<Dgemm>(fn)(kColMajor, kNoTrans, kNoTrans, 2, 2, 2, 1.0, a, 2, b, 2, 0.0, c, 2);
    return c[0] == 19 && c[1] == 43 && c[2] == 22 && c[3] == 50; // [[19,22],[43,50]]
}

template <class Int>
bool dscalWorks(void* fn) {
    using Dscal = void (*)(Int, double, double*, Int);
    double x[3] = {1, 2, 3};
    reinterpret_cast<Dscal>(fn)(3, 2.0, x, 1);
    return x[0] == 2 && x[1] == 4 && x[2] == 6;
}

} // namespace

TEST_CASE("Default search is the Shipped baseline of each width, found next to libblasius", "[shipped_baseline][default]") {
    for (const auto width : {LP64, ILP64}) {
        // Nothing configured: the Default search is the Baseline provider, which is the Shipped baseline.
        const auto candidates = providers::baselineCandidates(width);
        REQUIRE(candidates.size() == 1);
        const auto& c = candidates.front();
        if (kEmbedded) {
            // Registered from this executable, which links it; no baseline files.
            REQUIRE(c.registered != nullptr);
            REQUIRE(c.registered->word == "shipped-baseline");
            REQUIRE(c.registered->width == width);
            REQUIRE(c.registered->routines > 0);
            REQUIRE(fs::path{c.lib_path}.filename() == "blasius_shipped_baseline_tests");
            REQUIRE_FALSE(fs::exists(exeDir() / "blasius"));
        } else {
            REQUIRE(c.registered == nullptr);
            REQUIRE(fs::weakly_canonical(fs::path{c.lib_path}.parent_path()) == exeDir() / "blasius");
            REQUIRE(startsWith(stem(c.lib_path), baselineFile(width)));
        }
        REQUIRE(c.prefix == (width == ILP64 ? "blasius_ilp64_" : "blasius_lp64_"));
        REQUIRE(c.index_width == width);
        // No system probing: nothing but the baseline is a candidate.
        REQUIRE(c.lib_path.find("scipy") == std::string::npos);
        REQUIRE(stem(c.lib_path).find("libopenblas") == std::string::npos);
        REQUIRE(stem(c.lib_path).find("mkl") == std::string::npos);
        // A fresh table's first use lands on it.
        DispatchTable table;
        REQUIRE(table.ensureProvider(width).has_value());
        REQUIRE(table.slotInfo(width).library_path == c.lib_path);
        REQUIRE(table.slotInfo(width).binding_mode == baselineBinding());
    }
}

TEST_CASE("The Shipped baseline path is built from the directory it is given", "[shipped_baseline][default]") {
    const auto lp = providers::shippedBaselineIn("/opt/x/lib/blasius", LP64);
    REQUIRE(lp.size() == 1);
    REQUIRE(fs::path{lp.front().lib_path}.parent_path() == "/opt/x/lib/blasius");
    REQUIRE(startsWith(stem(lp.front().lib_path), "libblasius_openblas_lp64"));
    const auto ilp = providers::shippedBaselineIn("/opt/x/lib/blasius", ILP64);
    REQUIRE(ilp.size() == 1);
    REQUIRE(startsWith(stem(ilp.front().lib_path), "libblasius_openblas_ilp64"));
}

TEST_CASE("With nothing configured the first dgemm runs on the LP64 Shipped baseline", "[shipped_baseline][stubs]") {
    clearProviderEnvironment();
    auto& table = DispatchTable::instance();
    table.reset();
    REQUIRE_FALSE(table.hasProvider(LP64));

    const double a[4] = {1, 3, 2, 4};
    const double b[4] = {5, 7, 6, 8};
    double c[4] = {0, 0, 0, 0};
    blasius_cblas_dgemm(kColMajor, kNoTrans, kNoTrans, 2, 2, 2, 1.0, a, 2, b, 2, 0.0, c, 2);
    REQUIRE(c[0] == 19);
    REQUIRE(c[3] == 50);

    const auto info = table.slotInfo(LP64);
    REQUIRE(info.active);
    REQUIRE(isBaselineName(info.provider_name, LP64));
    REQUIRE(info.binding_mode == baselineBinding());
    REQUIRE(info.prefix == "blasius_lp64_");
    REQUIRE_FALSE(table.hasProvider(ILP64)); // the other width was never asked
    REQUIRE_FALSE(systemBlasLoaded());
    table.reset();
}

TEST_CASE("With nothing configured the first ILP64 dgemm runs on the ILP64 Shipped baseline", "[shipped_baseline][stubs]") {
    clearProviderEnvironment();
    auto& table = DispatchTable::instance();
    table.reset();

    const double a[4] = {1, 3, 2, 4};
    const double b[4] = {5, 7, 6, 8};
    double c[4] = {0, 0, 0, 0};
    blasius_cblas_dgemm_64(kColMajor, kNoTrans, kNoTrans, 2, 2, 2, 1.0, a, 2, b, 2, 0.0, c, 2);
    REQUIRE(c[0] == 19);
    REQUIRE(c[3] == 50);

    const auto info = table.slotInfo(ILP64);
    REQUIRE(info.active);
    REQUIRE(isBaselineName(info.provider_name, ILP64));
    REQUIRE(info.binding_mode == baselineBinding());
    REQUIRE(info.prefix == "blasius_ilp64_");
    REQUIRE_FALSE(table.hasProvider(LP64));
    REQUIRE_FALSE(systemBlasLoaded());
    table.reset();
}

TEST_CASE("LAPACKE_dgesvxx, which the Shipped baseline lacks, returns the Unserved info", "[shipped_baseline][unserved]") {
    // XBLAS's extra-precise drivers are not in the Shipped baseline, so with
    // nothing configured dgesvxx is Unserved at both widths.
    clearProviderEnvironment();
    auto& table = DispatchTable::instance();
    table.reset();

    double a = 2.0;
    double x = 3.0;
    char equed = 'N';
    blasius_int ipiv = 5;
    const blasius_int info =
        blasius_LAPACKE_dgesvxx(kColMajor, 'N', 'N', 1, 1, &a, 1, &a, 1, &ipiv, &equed, &a, &a, &a, 1, &x, 1, &a, &a, &a, 1, &a, &a, 0, &x);
    REQUIRE(info == BLASIUS_LAPACK_INFO_UNSERVED);
    blasius_int64 ipiv64 = 5;
    const blasius_int64 info64 = blasius_LAPACKE_dgesvxx_64(kColMajor, 'N', 'N', 1, 1, &a, 1, &a, 1, &ipiv64, &equed, &a, &a, &a, 1, &x, 1,
                                                            &a, &a, &a, 1, &a, &a, 0, &x);
    REQUIRE(info64 == blasius_int64{BLASIUS_LAPACK_INFO_UNSERVED});
    REQUIRE((a == 2.0 && x == 3.0 && equed == 'N' && ipiv == 5 && ipiv64 == 5));
    REQUIRE(isBaselineName(table.slotInfo(LP64).provider_name, LP64));
    REQUIRE(table.lookup("LAPACKE_dgesvxx", ILP64).status == Status::Unserved);
    table.reset();
}

TEST_CASE("A system OpenBLAS or scipy-openblas is not picked up without being named", "[shipped_baseline][default]") {
    clearProviderEnvironment();
    std::array<DispatchTable, 2> tables; // keep both providers loaded for the module checks
    for (const auto width : {LP64, ILP64}) {
        auto& table = tables[width == ILP64 ? 1 : 0];
        REQUIRE(table.loadDefaultProvider(width).has_value());
        const auto info = table.slotInfo(width);
        REQUIRE(isBaselineName(info.provider_name, width));
        auto* const dgemm = table.lookup("cblas_dgemm", width).fn;
        REQUIRE(dgemm != nullptr);
        REQUIRE(isBaselineEntry(dgemm, "cblas_dgemm", width));
    }
    // The distro's libopenblas is on the machine for the checks that mean
    // something, but the process must not have loaded it, or MKL, or BLIS.
    REQUIRE_FALSE(systemBlasLoaded());
    // Embedded, no baseline file is opened at all.
    REQUIRE(anyModuleContains("libblasius_openblas_lp64") == !kEmbedded);
    REQUIRE(anyModuleContains("libblasius_openblas_ilp64") == !kEmbedded);
}

TEST_CASE("The Shipped baseline computes correctly at both widths", "[shipped_baseline][default]") {
    clearProviderEnvironment();
    DispatchTable table;
    REQUIRE(table.loadDefaultProvider(LP64).has_value());
    REQUIRE(table.loadDefaultProvider(ILP64).has_value());
    REQUIRE(dgemmWorks<std::int32_t>(table.lookup("cblas_dgemm", LP64).fn));
    REQUIRE(dgemmWorks<std::int64_t>(table.lookup("cblas_dgemm", ILP64).fn));
}

TEST_CASE("An unavailable named provider falls back to the Baseline provider", "[shipped_baseline][default]") {
    clearProviderEnvironment();
    setenv("BLASIUS_BLAS_LIB", kNoSuchLibrary, 1);
    setenv("BLASIUS_INDEX_WIDTH", "lp64", 1);
    DispatchTable table;
    REQUIRE(table.loadDefaultProvider(LP64).has_value());
    REQUIRE(isBaselineName(table.slotInfo(LP64).provider_name, LP64));

    // on_missing=abort turns it into a failure, with nothing loaded.
    DispatchTable strict;
    strict.setOnMissing(OnMissing::Abort);
    REQUIRE(toStatus(strict.loadDefaultProvider(LP64)) == Status::NoProvider);
    REQUIRE_FALSE(strict.hasProvider(LP64));
    clearProviderEnvironment();
}

TEST_CASE("A Gap on a fake Active provider goes to the Shipped baseline of the same width", "[shipped_baseline][gap]") {
    clearProviderEnvironment();
    for (const auto width : {LP64, ILP64}) {
        DispatchTable table;
        // The fixture serves ddot and dasum; dscal and drotmg are Gaps.
        const cfg::ProviderConfig active{
            .lib_path = GAP_ACTIVE_LIB,
            .prefix = "fxa_",
            .suffix = width == ILP64 ? "64_" : "",
            .index_width = width,
        };
        REQUIRE(table.swap(active).has_value());

        const auto route = table.routeOf("cblas_dscal", width);
        REQUIRE(route.has_value());
        REQUIRE(route->route == Route::GapBaseline);
        REQUIRE(isBaselinePath(route->provider, width));

        void* dscal = table.lookup("cblas_dscal", width).fn;
        REQUIRE(dscal != nullptr);
        // The same width's baseline: its own dscal, not the other width's.
        REQUIRE(isBaselineEntry(dscal, "cblas_dscal", width));
        REQUIRE((width == ILP64 ? dscalWorks<std::int64_t>(dscal) : dscalWorks<std::int32_t>(dscal)));

        const auto report = table.coverage(Surface::Cblas, width);
        REQUIRE(isBaselinePath(report.baseline_provider, width));
    }
}

TEST_CASE("A spec lookup in a fresh process runs first-use resolution", "[shipped_baseline][lookup]") {
    // A lookup returns what dispatch would call now, and
    // a call on an unresolved Slot resolves it. Nothing configured here, so
    // that is the Default search's provider: the Shipped baseline.
    clearProviderEnvironment();
    auto& table = DispatchTable::instance();
    REQUIRE_FALSE(table.hasProvider(LP64));
    const auto l = table.lookup("cblas_dgemm", LP64);
    REQUIRE(l.status == Status::Ok);
    REQUIRE(isBaselineName(table.slotInfo(LP64).provider_name, LP64));
    REQUIRE(dgemmWorks<std::int32_t>(l.fn));
}

TEST_CASE("An unloadable baseline= falls back to the Shipped baseline with a Warning", "[shipped_baseline][gap]") {
    clearProviderEnvironment();
    setenv("BLASIUS_DENSE_LP64_PROVIDER", GAP_ACTIVE_LIB ",prefix=fxa_", 1);
    setenv("BLASIUS_DENSE_LP64_BASELINE", "/nonexistent/libno_such_baseline.so", 1);
    DispatchTable table; // its resolver reads the environment at first use
    std::ostringstream captured;
    auto* old = std::cerr.rdbuf(captured.rdbuf());
    const auto route = table.routeOf("cblas_dscal", LP64); // routeOf does not resolve: load first
    REQUIRE(table.ensureProvider(LP64).has_value());
    const auto dscal = table.lookup("cblas_dscal", LP64);
    std::cerr.rdbuf(old);
    unsetenv("BLASIUS_DENSE_LP64_PROVIDER");
    unsetenv("BLASIUS_DENSE_LP64_BASELINE");
    (void)route;

    REQUIRE(dscal.found());
    REQUIRE(dscalWorks<std::int32_t>(dscal.fn));
    const auto after = table.routeOf("cblas_dscal", LP64);
    REQUIRE(after.has_value());
    REQUIRE(after->route == Route::GapBaseline);
    REQUIRE(isBaselinePath(after->provider, LP64));
    REQUIRE(captured.str().find("baseline '/nonexistent/libno_such_baseline.so' (env BLASIUS_DENSE_LP64_BASELINE) for lp64 could not be "
                                "loaded; the Shipped baseline serves Gaps instead") != std::string::npos);
}

TEST_CASE("An _ALL Swap is two Swaps: when the second width fails, the first keeps what it published", "[shipped_baseline][config][swap]") {
    // Through the path blasius_set_provider takes.
    clearProviderEnvironment();
    cfg::resolver_options opts;
    opts.getenv_fn = [](const char*) -> const char* { return nullptr; };
    opts.read_file = [](const std::string&, std::string&) { return false; };
    cfg::resolver resolver{opts};
    DispatchTable dense{resolver};
    sparse::SparseSlots sparse{resolver};
    Configuration conf{resolver, dense, sparse};

    // Both widths resolve to the Gap fixture.
    for (const auto width : {LP64, ILP64}) {
        const std::string text = std::string{GAP_ACTIVE_LIB} + ",prefix=fxa_" + (width == ILP64 ? ",suffix=64_" : "");
        std::string storage;
        const auto parsed = provider_spec::parse(text, storage);
        REQUIRE(parsed.has_value());
        const provider_spec& spec = *parsed;
        const auto slot = width == ILP64 ? cfg::slot::dense_ilp64 : cfg::slot::dense_lp64;
        REQUIRE(conf.provider(cfg::tier::application, slot, spec).code == status::ok);
        REQUIRE(dense.ensureProvider(width).has_value());
        REQUIRE(dense.slotInfo(width).library_path == GAP_ACTIVE_LIB);
    }

    // From now on every ILP64 prepare is refused.
    REQUIRE(dense
                .insertPrepareStep("open",
                                   {.name = "test_refuse_ilp64",
                                    .every_swap = true,
                                    .run = [](detail::PrepareContext& ctx) -> Outcome {
                                        if (ctx.width == ILP64) { return fail(Status::RefusedOpenMpFamily); }
                                        return {};
                                    }})
                .has_value());

    provider_spec all;
    all.name = "shipped-baseline";
    const auto r = conf.provider(cfg::tier::application, cfg::slot::dense_all, all);
    REQUIRE(r.swap_attempted);
    REQUIRE(r.swap == Status::RefusedOpenMpFamily);

    // LP64 published the Shipped baseline; ILP64 kept the fixture and says why.
    REQUIRE(isBaselineName(dense.slotInfo(LP64).provider_name, LP64));
    REQUIRE(dense.slotInfo(ILP64).library_path == GAP_ACTIVE_LIB);
    REQUIRE(dense.slotInfo(ILP64).last_failure_status == Status::RefusedOpenMpFamily);

    // The configuration records only what published.
    const auto lp = resolver.view(cfg::surface::dense, cfg::width::lp64).provider;
    REQUIRE(lp.prov.src == cfg::source::application);
    REQUIRE(lp.stated.to_string() == "shipped-baseline");
    const auto ilp = resolver.view(cfg::surface::dense, cfg::width::ilp64).provider;
    REQUIRE(ilp.stated.path == std::string{GAP_ACTIVE_LIB});
}

namespace {

/** @brief The public omp value for a preset family, as introspection reports it. */
omp publicFamily(presets::OpenMpFamily f) {
    switch (f) {
        case presets::OpenMpFamily::Gnu: return omp::gnu;
        case presets::OpenMpFamily::Llvm: return omp::llvm;
        case presets::OpenMpFamily::Intel: return omp::intel;
        case presets::OpenMpFamily::None: break;
    }
    return omp::none;
}

/** @brief The thread control each threading variant answers to. */
ThreadControlKind expectedThreadControl() {
    if (cfg::kShippedBaselineThreading == "openmp") { return ThreadControlKind::OpenMP; }
    if (cfg::kShippedBaselineThreading == "serial") { return ThreadControlKind::None; }
    return ThreadControlKind::OpenBLAS;
}

} // namespace

TEST_CASE("The Shipped baseline's facts are the threading variant it was built as", "[shipped_baseline][threading]") {
    // presets/providers.toml states the pthreads build; an openmp or serial
    // build must override that at run time.
    INFO("BLASIUS_BASELINE_THREADING=" << cfg::kShippedBaselineThreading);
    const bool openmp = cfg::kShippedBaselineThreading == "openmp";
    REQUIRE((cfg::kShippedBaselineOpenMpFamily != presets::OpenMpFamily::None) == openmp);
    clearProviderEnvironment();
    for (const auto width : {LP64, ILP64}) {
        const auto candidates = providers::baselineCandidates(width);
        REQUIRE(candidates.size() == 1);
        REQUIRE(candidates.front().openmp_family == cfg::kShippedBaselineOpenMpFamily);
        REQUIRE(candidates.front().threading == cfg::shippedBaselineThreading());

        // Thread control is what the library itself reports (openblas_get_parallel):
        // OpenBLAS's setter for pthreads, OpenMP's for openmp (never
        // openblas_set_num_threads), none for serial.
        DispatchTable table;
        REQUIRE(table.loadDefaultProvider(width).has_value());
        REQUIRE(table.slotInfo(width).thread_control == expectedThreadControl());
        if (expectedThreadControl() == ThreadControlKind::None) {
            REQUIRE(toStatus(table.setNumThreads(2, width)) == Status::SymbolNotFound);
        } else {
            REQUIRE(table.setNumThreads(3, width).has_value());
            REQUIRE(table.providerNumThreads(width) == 3);
        }
    }

    // Introspection: the effective identity of `shipped-baseline` reports the family linked.
    cfg::resolver_options opts;
    opts.getenv_fn = [](const char* name) -> const char* {
        return std::string_view{name} == "BLASIUS_DENSE_LP64_PROVIDER" ? "shipped-baseline" : nullptr;
    };
    opts.read_file = [](const std::string&, std::string&) { return false; };
    cfg::resolver resolver{opts};
    const auto chosen = resolver.view(cfg::surface::dense, cfg::width::lp64).provider;
    REQUIRE(chosen.preset == presets::Provider::ShippedBaseline);
    REQUIRE(chosen.effective.omp == publicFamily(cfg::kShippedBaselineOpenMpFamily));
}

TEST_CASE("A stated OpenMP family alone refuses nothing beside the Shipped baseline", "[shipped_baseline][threading][swap]") {
    // No refusal by stated family pair: what refuses is the measured
    // serving runtime object (test_pipeline fixtures, `pipeline.omp_*`), never the preset's
    // `openmp_family`. A provider stated to link Intel's runtime that no runtime serves is taken
    // whatever the Shipped baseline is built on.
    clearProviderEnvironment();
    DispatchTable table;
    REQUIRE(table.loadDefaultProvider(LP64).has_value());
    // The stand-in: the Gap fixture, stated to link Intel's runtime.
    cfg::ProviderConfig intel{
        .lib_path = GAP_ACTIVE_LIB,
        .prefix = "fxa_",
        .suffix = "64_",
        .index_width = ILP64,
    };
    intel.openmp_family = presets::OpenMpFamily::Intel;
    INFO("baseline OpenMP family: " << static_cast<int>(cfg::kShippedBaselineOpenMpFamily));
    REQUIRE(table.swap(intel).has_value());
    REQUIRE(table.slotInfo(ILP64).library_path == GAP_ACTIVE_LIB);
}

TEST_CASE("Eight concurrent Consumer threads get correct dgemm and dgetrf from the Shipped baseline",
          "[shipped_baseline][threading][stubs]") {
    // The serial variant is built with USE_LOCKING, which is
    // what makes it safe for concurrent callers; every variant must pass, and
    // under TSan.
    clearProviderEnvironment();
    constexpr int kThreads = 8;
    constexpr int kN = 48;
    constexpr std::size_t kElems = std::size_t{kN} * kN;
    constexpr int kRounds = 20;
    std::atomic<int> failures{0};
    const auto work = [&failures](int seed) {
        std::vector<double> a(kElems);
        std::vector<double> b(kElems);
        std::vector<double> c(kElems);
        std::vector<int> ipiv(kN);
        for (int round = 0; round < kRounds; ++round) {
            // A diagonally dominant, different per thread and round.
            for (int j = 0; j < kN; ++j) {
                for (int i = 0; i < kN; ++i) {
                    a[i + (j * kN)] = i == j ? 2.0 * kN : 1.0 / (1.0 + i + (2.0 * j) + seed + round);
                    b[i + (j * kN)] = ((i + j) % 3) - 1.0;
                }
            }
            blasius_cblas_dgemm(kColMajor, kNoTrans, kNoTrans, kN, kN, kN, 1.0, a.data(), kN, b.data(), kN, 0.0, c.data(), kN);
            for (int j = 0; j < kN; j += 7) {
                for (int i = 0; i < kN; i += 5) {
                    double want = 0.0;
                    for (int k = 0; k < kN; ++k) {
                        want += a[i + (k * kN)] * b[k + (j * kN)];
                    }
                    if (std::abs(c[i + (j * kN)] - want) > 1e-10) { failures.fetch_add(1); }
                }
            }
            // dgetrf, checked by rebuilding P*A from L*U.
            std::vector<double> lu = a;
            if (blasius_LAPACKE_dgetrf(kColMajor, kN, kN, lu.data(), kN, ipiv.data()) != 0) {
                failures.fetch_add(1);
                continue;
            }
            std::vector<double> pa = a;
            for (int i = 0; i < kN; ++i) {
                const int p = ipiv[i] - 1;
                if (p < i || p >= kN) {
                    failures.fetch_add(1);
                    break;
                }
                for (int j = 0; j < kN; ++j) {
                    std::swap(pa[i + (j * kN)], pa[p + (j * kN)]);
                }
            }
            for (int j = 0; j < kN; ++j) {
                for (int i = 0; i < kN; ++i) {
                    double sum = 0.0;
                    for (int k = 0; k <= std::min(i, j); ++k) {
                        sum += (k == i ? 1.0 : lu[i + (k * kN)]) * lu[k + (j * kN)];
                    }
                    if (std::abs(sum - pa[i + (j * kN)]) > 1e-9) { failures.fetch_add(1); }
                }
            }
        }
    };
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back(work, t);
    }
    for (auto& t : threads) {
        t.join();
    }
    REQUIRE(failures.load() == 0);
    REQUIRE(isBaselineName(DispatchTable::instance().slotInfo(LP64).provider_name, LP64));
    DispatchTable::instance().reset();
}

#ifdef __APPLE__
extern "C" {
double blasius_ddot_(const std::int32_t*, const double*, const std::int32_t*, const double*, const std::int32_t*);
double blasius_ddot_64_(const std::int64_t*, const double*, const std::int64_t*, const double*, const std::int64_t*);
void blasius_dgemmtr_(const char*, const char*, const char*, const std::int32_t*, const std::int32_t*, const double*, const double*,
                      const std::int32_t*, const double*, const std::int32_t*, const double*, double*, const std::int32_t*, std::size_t,
                      std::size_t, std::size_t);
void blasius_dgemmtr_64_(const char*, const char*, const char*, const std::int64_t*, const std::int64_t*, const double*, const double*,
                         const std::int64_t*, const double*, const std::int64_t*, const double*, double*, const std::int64_t*, std::size_t,
                         std::size_t, std::size_t);
void* blasius_detail_fortran_target(std::uint32_t code) noexcept;
}

namespace {

/** @brief Whether `fn` is in Accelerate, and not in the Shipped baseline. */
bool inAccelerate(const void* fn) {
    Dl_info info{};
    return dladdr(fn, &info) != 0 && std::string_view{info.dli_fname}.find("Accelerate.framework") != std::string_view::npos;
}

/** @brief What a Fortran entry point calls. */
void* fortranTarget(detail::FortranRoutine routine, cfg::IndexWidth width) {
    return blasius_detail_fortran_target((static_cast<std::uint32_t>(routine) * 2) + (width == ILP64 ? 1 : 0));
}

} // namespace

TEST_CASE("Swapping Accelerate and the Shipped baseline moves the C and the Fortran names together",
          "[shipped_baseline][accelerate][fortran_names]") {
    auto& table = DispatchTable::instance();
    const std::array<double, 3> x{1.0, 2.0, 3.0};
    for (const auto width : {LP64, ILP64}) {
        const auto check = [&](bool accelerate) {
            CHECK(inAccelerate(fortranTarget(detail::FortranRoutine::ddot, width)) == accelerate);
            CHECK(inAccelerate(fortranTarget(detail::FortranRoutine::dgesv, width)) == accelerate);
            CHECK(inAccelerate(table.lookup("cblas_ddot", width).fn) == accelerate);
            if (width == ILP64) {
                const std::int64_t n = 3;
                const std::int64_t one = 1;
                CHECK(blasius_ddot_64_(&n, x.data(), &one, x.data(), &one) == 14.0);
            } else {
                const std::int32_t n = 3;
                const std::int32_t one = 1;
                CHECK(blasius_ddot_(&n, x.data(), &one, x.data(), &one) == 14.0);
            }
        };
        const auto accelerate = test::presetConfig("accelerate", width);
        for (int round = 0; round < 2; ++round) {
            REQUIRE(table.swap(accelerate).has_value());
            check(true);
            REQUIRE(table.swap(providers::baselineCandidates(width).front()).has_value());
            check(false);
        }
    }
}

TEST_CASE("The Shipped baseline serves the Fortran names Accelerate lacks", "[shipped_baseline][accelerate][fortran_names][gap]") {
    // C = A**T * B with A the identity; only the upper triangle is written.
    const std::array<double, 4> a{1.0, 0.0, 0.0, 1.0};
    const std::array<double, 4> b{1.0, 2.0, 3.0, 4.0};
    const std::array<double, 4> want{1.0, -1.0, 3.0, 4.0};
    const double one = 1.0;
    const double zero = 0.0;
    auto& table = DispatchTable::instance();
    table.setOnMissing(OnMissing::Baseline);
    for (const auto width : {LP64, ILP64}) {
        REQUIRE(table.swap(test::presetConfig("accelerate", width)).has_value());
        std::array<double, 4> c{-1.0, -1.0, -1.0, -1.0};
        if (width == ILP64) {
            const std::int64_t n = 2;
            blasius_dgemmtr_64_("U", "T", "N", &n, &n, &one, a.data(), &n, b.data(), &n, &zero, c.data(), &n, 1, 1, 1);
        } else {
            const std::int32_t n = 2;
            blasius_dgemmtr_("U", "T", "N", &n, &n, &one, a.data(), &n, b.data(), &n, &zero, c.data(), &n, 1, 1, 1);
        }
        CHECK(c == want);
        for (const auto routine : {detail::FortranRoutine::lsame, detail::FortranRoutine::scabs1, detail::FortranRoutine::dcabs1,
                                   detail::FortranRoutine::second, detail::FortranRoutine::dsecnd, detail::FortranRoutine::xerbla_array}) {
            CHECK_FALSE(inAccelerate(fortranTarget(routine, width)));
        }
    }
}
#endif // __APPLE__
// NOLINTEND(concurrency-mt-unsafe)
// NOLINTEND(bugprone-unchecked-optional-access)
