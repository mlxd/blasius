// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_cblas_route.cpp
 * @brief CBLAS routed through the Adapter (ADR 0012): the per-provider
 *        `cblas = auto | native | adapter` field, composite entries and their Swap safety,
 *        pinned Adapter entries for lookups that share a slot with LAPACKE, the zero-served
 *        Warning, and the `adapter` coverage route.
 *
 * Fixtures (test_fortran_provider.c with test_fortran_blas_provider.c): Fortran-only providers
 * with BLAS and LAPACK and no native CBLAS, tagged 11 and 12 (`blas_a`, `blas_b`), and one tagged
 * 13 that also has a native `cblas_ddot` (`blas_native`). Fortran ddot returns `sum + 1000 * tag`
 * and the native cblas_ddot returns `-1000 * tag`, so a result names the provider that ran. The
 * Fortran-LAPACK-only fixture tagged 1 (`a`) has no BLAS at all. The Gap baseline fixture (`fxb_`)
 * has a native cblas_ddot (10 * the dot product) and no cblas_daxpy.
 *
 * Cases that call through the stubs use the process-wide table, so ctest runs each case in its own
 * process. Under ThreadSanitizer, for the Swap race: `ctest --preset tsan -L adapter_route`.
 */
// The tests spell their 64-bit indices `long long`.
#define BLASIUS_INT64 long long
#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "blasius/blasius.h"
#include "blasius_test_nocore.h"
#include "cblas_adapter.hpp"
#include "configuration.hpp"
#include "dispatch_table.hpp"
#include "lapacke_adapter.hpp"
#include "test_helpers.hpp"
#include "test_presets.hpp"

#if defined(__unix__) || defined(__APPLE__)
#include <csignal>
#include <cstdio>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace blasius;
namespace cfg = blasius::config;

#ifndef FORTRAN_PROVIDER_BLAS_A
#error "FORTRAN_PROVIDER_A/BLAS_A/BLAS_B/BLAS_NATIVE and GAP_BASELINE_LIB must name the fixture libraries"
#endif

namespace {

/**
 * @brief How long a race test waits for caller progress before it fails.
 *        Only a caller stuck in a call should get near it, not a loaded machine.
 */
constexpr auto kStallLimit = std::chrono::seconds(60);

/**
 * @brief Waits until `ready()` holds, yielding between polls; false if it
 *        still does not hold after kStallLimit.
 *
 * The start gate of the race tests below. Their Swaps or baseline= changes can
 * all finish before a loaded machine (a full `ctest -j8`) schedules a new
 * caller thread, which leaves the race untested and the liveness check at zero
 * calls. So the race is made to happen rather than hoped for, as
 * in test_swap.cpp: changing starts once every caller has finished a first
 * call, and a further call must finish after the last change. The
 * deadline turns a caller stuck in a call into a failed test, not a hang.
 */
template <class Ready>
bool waitFor(Ready ready) {
    const auto deadline = std::chrono::steady_clock::now() + kStallLimit;
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= deadline) { return false; }
        std::this_thread::yield();
    }
    return true;
}

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;
constexpr int kColMajor = 102;

/** @brief A fixture under the `fxf_` Symbol mangling, `cblas` and `lapacke` as given. */
cfg::ProviderConfig fortranFx(const char* lib, cfg::IndexWidth width, cfg::CblasSource cblas = cfg::CblasSource::Auto,
                              cfg::LapackeSource lapacke = cfg::LapackeSource::Auto) {
    return {
        .lib_path = lib,
        .prefix = "fxf_",
        .suffix = width == ILP64 ? "64_" : "",
        .index_width = width,
        .lapacke = lapacke,
        .cblas = cblas,
    };
}

std::vector<cfg::ProviderConfig> gapBaseline(cfg::IndexWidth width) {
    return {
        {.lib_path = GAP_BASELINE_LIB, .prefix = "fxb_", .suffix = width == ILP64 ? "64_" : "", .index_width = width},
    };
}

/** @brief Captures what BLASius logs (std::cerr) while alive. */
class LogCapture {
  public:
    LogCapture() : old_(std::cerr.rdbuf(out_.rdbuf())) {}
    ~LogCapture() { std::cerr.rdbuf(old_); }
    LogCapture(const LogCapture&) = delete;
    LogCapture(LogCapture&&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;
    LogCapture& operator=(LogCapture&&) = delete;
    [[nodiscard]] std::string text() const { return out_.str(); }

  private:
    std::ostringstream out_;
    std::streambuf* old_;
};

std::size_t count(const std::string& haystack, const std::string& needle) {
    std::size_t n = 0;
    for (auto pos = haystack.find(needle); pos != std::string::npos; pos = haystack.find(needle, pos + needle.size())) {
        ++n;
    }
    return n;
}

/** @brief cblas_ddot of n ones through the stub of `width`. */
double ddot(cfg::IndexWidth width, int n = 3) {
    const std::vector<double> x(static_cast<std::size_t>(n), 1.0);
    return width == ILP64 ? cblas_ddot_64(n, x.data(), 1, x.data(), 1) : cblas_ddot(n, x.data(), 1, x.data(), 1);
}

/** @brief y[0] after cblas_daxpy(1, 2, {3}, {0}) through the stub: 10 * tag + 6 when the Fortran daxpy ran. */
double daxpy(cfg::IndexWidth width) {
    const double x[1] = {3.0};
    double y[1] = {0.0};
    if (width == ILP64) {
        cblas_daxpy_64(1, 2.0, x, 1, y, 1);
    } else {
        cblas_daxpy(1, 2.0, x, 1, y, 1);
    }
    return y[0];
}

using ddot32_t = double(int, const double*, int, const double*, int);
using ddot64_t = double(long long, const double*, long long, const double*, long long);

/** @brief cblas_ddot of n ones through `fn`, a looked-up entry of `width`. */
double ddotThrough(void* fn, cfg::IndexWidth width, int n = 3) {
    const std::vector<double> x(static_cast<std::size_t>(n), 1.0);
    return width == ILP64 ? reinterpret_cast<ddot64_t*>(fn)(n, x.data(), 1, x.data(), 1)
                          : reinterpret_cast<ddot32_t*>(fn)(n, x.data(), 1, x.data(), 1);
}

/** @brief The CBLAS routines of the dense Surface the CBLAS Adapter builds. */
std::size_t adapterBuiltCblas() {
    std::size_t n = 0;
    for (std::size_t i = 0; i < detail::kCblasRoutineCount; ++i) {
        if (cblas_adapter::builds(detail::routineName(static_cast<detail::DenseRoutine>(i)))) { ++n; }
    }
    return n;
}

/** @brief A fake process environment and config file for a private resolver. */
struct FakeProcess {
    std::map<std::string, std::string> env;
    std::map<std::string, std::string> files;

    cfg::resolver_options options() {
        cfg::resolver_options o;
        o.getenv_fn = [this](const char* name) -> const char* {
            const auto it = env.find(name);
            return it == env.end() ? nullptr : it->second.c_str();
        };
        o.read_file = [this](const std::string& path, std::string& out) {
            const auto it = files.find(path);
            if (it == files.end()) { return false; }
            out = it->second;
            return true;
        };
        o.library_dir = [] { return std::string{}; };
        return o;
    }
};

} // namespace

/**
 * @brief The pool cases need slots; a BLASIUS_ADAPTER_PIN_SLOTS=0 build runs the others only.
 */
#define REQUIRE_PIN_SLOTS()                                                                         \
    do {                                                                                            \
        if (detail::adapterPinSlots() == 0) { SKIP("this build has BLASIUS_ADAPTER_PIN_SLOTS=0"); } \
    } while (false)

// ------------------------------------------------------------ the Adapter route

TEST_CASE("A provider with Fortran BLAS only serves every CBLAS routine through the Adapter, under auto and adapter",
          "[adapter_route][cblas]") {
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&gapBaseline);
    for (const auto source : {cfg::CblasSource::Auto, cfg::CblasSource::Adapter}) {
        for (const auto width : {LP64, ILP64}) {
            INFO((width == ILP64 ? "ILP64" : "LP64"));
            REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_A, width, source)).has_value());

            const auto report = table.coverage(Surface::Cblas, width);
            REQUIRE(report.active);
            CHECK(report.native_count == 0);
            CHECK(report.adapter_count == adapterBuiltCblas());
            CHECK(report.adapter_count > 100);
            CHECK(report.gaps.empty()); // the fixture has every Fortran BLAS routine
            CHECK(report.native_count + report.adapter_count + report.gaps.size() == report.routine_count);
            const auto route = table.routeOf("cblas_zgemm", width);
            REQUIRE(route.has_value());
            CHECK(blasius::test::required(route).route == Route::Adapter);
            CHECK(blasius::test::required(route).provider == FORTRAN_PROVIDER_BLAS_A);
            // LAPACKE keeps its own field: this provider's is `auto`, which lands on its Fortran LAPACK.
            CHECK(blasius::test::required(table.routeOf("LAPACKE_dgesv", width)).route == Route::Adapter);
        }
        // Calls through the public stubs land on the fixture's Fortran routines.
        CHECK(ddot(LP64) == 3.0 + 11000.0);
        CHECK(ddot(ILP64) == 3.0 + 11000.0);
        CHECK(daxpy(LP64) == 110.0 + 6.0);
        CHECK(daxpy(ILP64) == 110.0 + 6.0);
    }
}

TEST_CASE("cblas=native on a Fortran-only provider makes its CBLAS Gaps to the baseline, with one Warning", "[adapter_route][cblas]") {
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&gapBaseline);
    {
        LogCapture log;
        REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64, cfg::CblasSource::Native)).has_value()); // the Swap succeeds
        const auto text = log.text();
        INFO(text);
        CHECK(count(text, "serves no CBLAS") == 1);
        CHECK(count(text, "[warning]") == 1);
        CHECK(text.find("serves no CBLAS (cblas=native: no fxf_cblas_ddot)") != std::string::npos);
        CHECK(text.find(FORTRAN_PROVIDER_BLAS_A) != std::string::npos);                    // the provider
        CHECK(text.find("dense lp64 Slot") != std::string::npos);                          // the Slot
        CHECK(text.find("baseline provider '" GAP_BASELINE_LIB "'") != std::string::npos); // where the Gaps go
    }

    const auto report = table.coverage(Surface::Cblas, LP64);
    CHECK(report.native_count == 0);
    CHECK(report.adapter_count == 0);
    CHECK(report.gaps.size() == report.routine_count);
    CHECK(blasius::test::required(table.routeOf("cblas_ddot", LP64)).route == Route::GapBaseline);
    CHECK(blasius::test::required(table.routeOf("cblas_ddot", LP64)).provider == GAP_BASELINE_LIB);
    CHECK(ddot(LP64) == 30.0); // the Gap baseline fixture's cblas_ddot: 10 * the dot product
    // Nothing serves daxpy and the Adapter never ran: Unserved (a call would log and abort).
    CHECK(blasius::test::required(table.routeOf("cblas_daxpy", LP64)).route == Route::Unserved);

    // The same library under `auto` is another provider identity: the Adapter serves it.
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64)).has_value());
    CHECK(ddot(LP64) == 3.0 + 11000.0);
}

TEST_CASE("A provider that serves no CBLAS at all warns once, naming the provider, the Slot and the baseline",
          "[adapter_route][cblas][on_missing]") {
    // Fortran LAPACK only: no native CBLAS and no Fortran BLAS, whatever `cblas` says.
    for (const auto source : {cfg::CblasSource::Auto, cfg::CblasSource::Adapter, cfg::CblasSource::Native}) {
        DispatchTable table;
        table.setBaselineSource(&gapBaseline);
        LogCapture log;
        REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, ILP64, source)).has_value());
        const auto text = log.text();
        INFO(text);
        CHECK(count(text, "serves no CBLAS") == 1);
        CHECK(text.find("dense ilp64 Slot") != std::string::npos);
        CHECK(text.find("baseline provider '" GAP_BASELINE_LIB "'") != std::string::npos);
        CHECK(table.coverage(Surface::Cblas, ILP64).adapter_count == 0);
    }
    {
        // Never a failure, on_missing=abort included: a Gap under abort aborts at the call, as for any provider.
        DispatchTable table;
        table.setOnMissing(OnMissing::Abort);
        LogCapture log;
        REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
        CHECK(count(log.text(), "serves no CBLAS") == 1);
    }
    {
        // A provider that serves CBLAS (natively or through the Adapter) does not warn.
        DispatchTable table;
        LogCapture log;
        REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64)).has_value());
        REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_NATIVE, LP64, cfg::CblasSource::Native)).has_value());
        CHECK(count(log.text(), "serves no CBLAS") == 0);
    }
}

TEST_CASE("A provider with some native cblas_* mixes native and Adapter routes per routine under auto", "[adapter_route][cblas]") {
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&gapBaseline);
    for (const auto width : {LP64, ILP64}) {
        INFO((width == ILP64 ? "ILP64" : "LP64"));
        REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_NATIVE, width)).has_value());
        CHECK(blasius::test::required(table.routeOf("cblas_ddot", width)).route == Route::Native);
        CHECK(blasius::test::required(table.routeOf("cblas_daxpy", width)).route == Route::Adapter);
        const auto report = table.coverage(Surface::Cblas, width);
        CHECK(report.native_count == 1);
        CHECK(report.adapter_count == adapterBuiltCblas() - 1);
        CHECK(report.native_count + report.adapter_count + report.gaps.size() == report.routine_count);
        CHECK(ddot(width) == -13000.0); // the provider's own cblas_ddot
        CHECK(daxpy(width) == 130.0 + 6.0);
    }

    // cblas=adapter is used even where the provider has a native routine.
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_NATIVE, LP64, cfg::CblasSource::Adapter)).has_value());
    CHECK(blasius::test::required(table.routeOf("cblas_ddot", LP64)).route == Route::Adapter);
    CHECK(ddot(LP64) == 3.0 + 13000.0);
    // cblas=native never is.
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_NATIVE, LP64, cfg::CblasSource::Native)).has_value());
    CHECK(blasius::test::required(table.routeOf("cblas_ddot", LP64)).route == Route::Native);
    CHECK(blasius::test::required(table.routeOf("cblas_daxpy", LP64)).route == Route::Unserved); // the baseline has no daxpy either
    CHECK(ddot(LP64) == -13000.0);
}

TEST_CASE("cblas does not change how LAPACKE is routed, and the other way round", "[adapter_route][cblas]") {
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&gapBaseline);
    // lapacke=native with cblas=adapter: CBLAS through the Adapter, every LAPACKE routine a Gap.
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64, cfg::CblasSource::Adapter, cfg::LapackeSource::Native)).has_value());
    CHECK(blasius::test::required(table.routeOf("cblas_ddot", LP64)).route == Route::Adapter);
    CHECK(blasius::test::required(table.routeOf("LAPACKE_dgesv", LP64)).route == Route::GapBaseline);
    // lapacke=adapter with cblas=native: the reverse.
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64, cfg::CblasSource::Native, cfg::LapackeSource::Adapter)).has_value());
    CHECK(blasius::test::required(table.routeOf("cblas_ddot", LP64)).route == Route::GapBaseline);
    CHECK(blasius::test::required(table.routeOf("LAPACKE_dgesv", LP64)).route == Route::Adapter);
}

TEST_CASE("cblas is set from every configuration source", "[adapter_route][cblas][config]") {
    const std::string lib = FORTRAN_PROVIDER_BLAS_A;
    const auto routeWith = [&lib](FakeProcess& p, const std::function<void(Configuration&)>& code = {}) {
        cfg::resolver r{p.options()};
        DispatchTable dense{r};
        sparse::SparseSlots sparse{r};
        Configuration conf{r, dense, sparse};
        dense.setBaselineSource(&gapBaseline);
        if (code) { code(conf); }
        REQUIRE(dense.loadDefaultProvider(LP64).has_value());
        REQUIRE(dense.slotInfo(LP64).library_path == lib);
        return dense.routeOf("cblas_ddot", LP64)->route;
    };

    SECTION("unstated: auto") {
        FakeProcess p;
        p.env["BLASIUS_DENSE_LP64_PROVIDER"] = lib + ",prefix=fxf_";
        CHECK(routeWith(p) == Route::Adapter);
    }
    SECTION("environment") {
        FakeProcess p;
        p.env["BLASIUS_DENSE_LP64_PROVIDER"] = lib + ",prefix=fxf_,cblas=native";
        CHECK(routeWith(p) == Route::GapBaseline);
    }
    SECTION("config file") {
        FakeProcess p;
        p.env["BLASIUS_CONFIG"] = "/fake/blasius.toml";
        p.files["/fake/blasius.toml"] = "dense.lp64.provider = \"" + lib + ",prefix=fxf_,cblas=native\"\n";
        CHECK(routeWith(p) == Route::GapBaseline);
    }
    SECTION("Consumer default and Application override, in code") {
        for (const auto t : {cfg::tier::consumer_default, cfg::tier::application}) {
            FakeProcess p;
            const auto text = lib + ",prefix=fxf_,cblas=native";
            std::string storage;
            const auto parsed = provider_spec::parse(text, storage);
            REQUIRE(parsed.has_value());
            const provider_spec& spec = *parsed;
            CHECK(routeWith(p, [&](Configuration& c) { REQUIRE(c.provider(t, cfg::slot::dense_lp64, spec).code == status::ok); }) ==
                  Route::GapBaseline);
        }
    }
    SECTION("a higher source's identity wins whole, cblas included") {
        FakeProcess p;
        p.env["BLASIUS_DENSE_LP64_PROVIDER"] = lib + ",prefix=fxf_";
        p.env["BLASIUS_CONFIG"] = "/fake/blasius.toml";
        p.files["/fake/blasius.toml"] = "dense.lp64.provider = \"" + lib + ",prefix=fxf_,cblas=native\"\n";
        CHECK(routeWith(p) == Route::Adapter);
    }
    SECTION("keys written on auto reach the provider a Best-available search picks") {
        // `auto,cblas=native`: the key rides along on every word of the search.
        FakeProcess p;
        p.env["BLASIUS_DENSE_LP64_PROVIDER"] = "auto,cblas=native";
        cfg::resolver r{p.options()};
        const auto choice = r.resolve(cfg::surface::dense, cfg::width::lp64);
        CHECK(choice.provider.stated.cblas == cblas::native);
    }
}

// ------------------------------------------------------------ composite entries and Swap

TEST_CASE("A CBLAS call that is in flight while another thread Swaps finishes on the provider it entered", "[adapter_route][cblas][race]") {
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64)).has_value());
    REQUIRE(ddot(LP64, 2000) == 2000.0 + 11000.0);

    constexpr int kCallers = 4;
    std::atomic<bool> stop{false};
    std::atomic<int> other{0};
    std::atomic<int> seen[2] = {};
    std::atomic<int> calls{0};
    std::atomic<int> started{0}; // callers that have finished a first call
    std::vector<std::thread> callers;
    callers.reserve(kCallers);
    for (int i = 0; i < kCallers; ++i) {
        callers.emplace_back([&] {
            bool first = true;
            while (!stop.load(std::memory_order_relaxed)) {
                // A long call, so that a Swap lands inside it: its result is one provider's, whole.
                const double r = ddot(LP64, 2000);
                if (r == 2000.0 + 11000.0) {
                    seen[0].fetch_add(1, std::memory_order_relaxed);
                } else if (r == 2000.0 + 12000.0) {
                    seen[1].fetch_add(1, std::memory_order_relaxed);
                } else {
                    other.fetch_add(1, std::memory_order_relaxed);
                }
                calls.fetch_add(1, std::memory_order_relaxed);
                if (first) {
                    started.fetch_add(1);
                    first = false;
                }
            }
        });
    }
    // Start gate: see waitFor.
    const bool all_started = waitFor([&] { return started.load() == kCallers; });
    for (int i = 0; all_started && i < 400; ++i) {
        REQUIRE(table.swap(fortranFx(i % 2 == 0 ? FORTRAN_PROVIDER_BLAS_B : FORTRAN_PROVIDER_BLAS_A, LP64)).has_value());
        std::this_thread::yield();
    }
    const int after = calls.load(std::memory_order_relaxed);
    const bool called_after = all_started && waitFor([&] { return calls.load(std::memory_order_relaxed) != after; });
    stop = true;
    for (auto& t : callers) {
        t.join();
    }

    INFO("calls on A: " << seen[0].load() << ", on B: " << seen[1].load() << ", callers started: " << started.load());
    CHECK(all_started);  // every caller was calling before the first Swap
    CHECK(called_after); // and a call finished after the last
    CHECK(other.load() == 0);
}

TEST_CASE("A CBLAS composite entry runs on the provider that is Active when it is entered", "[adapter_route][cblas][swap]") {
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64)).has_value());
    REQUIRE(ddot(LP64) == 3.0 + 11000.0);
    void* composite = detail::compositeEntry(LP64, detail::DenseRoutine::cblas_ddot);
    REQUIRE(composite != nullptr);
    CHECK(ddotThrough(composite, LP64) == 3.0 + 11000.0);

    // The native provider's own cblas_ddot, for a composite entered after the Swap.
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_NATIVE, LP64)).has_value());
    CHECK(ddotThrough(composite, LP64) == -13000.0);
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_B, LP64)).has_value());
    CHECK(ddotThrough(composite, LP64) == 3.0 + 12000.0);
}

// ------------------------------------------------------------ pinned Adapter entries (lookups)

TEST_CASE("Spec and named lookup of an Adapter-served CBLAS routine return a pinned entry at both widths",
          "[adapter_route][cblas][lookup][pin]") {
    REQUIRE_PIN_SLOTS();
    auto& table = DispatchTable::instance();
    for (const auto width : {LP64, ILP64}) {
        INFO((width == ILP64 ? "ILP64" : "LP64"));
        REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_A, width)).has_value());
        const auto a = table.lookup("cblas_ddot", width);
        REQUIRE(a.status == Status::Ok);
        REQUIRE(a.fn != nullptr);
        CHECK(a.fn != detail::compositeEntry(width, detail::DenseRoutine::cblas_ddot)); // which follows Swap
        CHECK(ddotThrough(a.fn, width) == 3.0 + 11000.0);
        CHECK(table.lookup("cblas_ddot", width).fn == a.fn);
        CHECK(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_BLAS_A, width), "cblas_ddot").fn == a.fn);

        const auto b = table.lookupNamed(fortranFx(FORTRAN_PROVIDER_BLAS_B, width), "cblas_ddot");
        REQUIRE(b.status == Status::Ok);
        CHECK(b.fn != a.fn);
        CHECK(ddotThrough(b.fn, width) == 3.0 + 12000.0);
        CHECK(detail::adapterPinSlotsUsed(width) == 2);
    }
    // The pointer stays pinned once the other provider is Active; the stub follows the Swap.
    const void* a32 = table.lookup("cblas_ddot", LP64).fn;
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_B, LP64)).has_value());
    CHECK(ddotThrough(const_cast<void*>(a32), LP64) == 3.0 + 11000.0);
    CHECK(ddot(LP64) == 3.0 + 12000.0);
}

TEST_CASE("A provider's LAPACKE and CBLAS lookups share one pinned slot", "[adapter_route][cblas][lookup][pin]") {
    REQUIRE_PIN_SLOTS();
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64)).has_value());
    const auto cblas = table.lookup("cblas_ddot", LP64);
    REQUIRE(cblas.status == Status::Ok);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 1);
    const auto lapacke = table.lookup("LAPACKE_dgesv", LP64);
    REQUIRE(lapacke.status == Status::Ok);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 1); // the same slot
    CHECK(cblas.fn != lapacke.fn);
    // Named lookups of the same identity, in the other order and from another configuration, too.
    CHECK(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64, cfg::CblasSource::Adapter), "cblas_ddot").fn == cblas.fn);
    CHECK(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64), "LAPACKE_dgesv").fn == lapacke.fn);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 1);
    // Both run on the slot's provider after a Swap away from it.
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_B, LP64)).has_value());
    CHECK(ddotThrough(cblas.fn, LP64) == 3.0 + 11000.0);
    double a[4] = {1.0, 0.0, 0.0, 1.0};
    double b[2] = {1.0, 1.0};
    int ipiv[2] = {};
    using dgesv32_t = int(int, int, int, double*, int, int*, double*, int);
    CHECK(reinterpret_cast<dgesv32_t*>(lapacke.fn)(kColMajor, 2, 1, a, 2, ipiv, b, 2) == 0);
    CHECK(b[0] == 110.0);
}

TEST_CASE("A lookup of a native CBLAS routine returns the provider's own symbol, not a pinned entry",
          "[adapter_route][cblas][lookup][pin]") {
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_NATIVE, LP64)).has_value());
    const auto native = table.lookup("cblas_ddot", LP64);
    REQUIRE(native.status == Status::Ok);
    CHECK(ddotThrough(native.fn, LP64) == -13000.0);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 0); // no slot assigned
}

TEST_CASE("A pinned CBLAS entry keeps its provider while another thread Swaps", "[adapter_route][cblas][race][pin]") {
    REQUIRE_PIN_SLOTS();
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64)).has_value());
    const auto a = table.lookup("cblas_ddot", LP64);
    const auto b = table.lookupNamed(fortranFx(FORTRAN_PROVIDER_BLAS_B, LP64), "cblas_ddot");
    REQUIRE(a.status == Status::Ok);
    REQUIRE(b.status == Status::Ok);

    constexpr int kCallers = 4;
    std::atomic<bool> stop{false};
    std::atomic<int> wrong{0};
    std::atomic<int> calls{0};
    std::atomic<int> started{0}; // callers that have finished a first call
    std::vector<std::thread> callers;
    callers.reserve(kCallers);
    for (int i = 0; i < kCallers; ++i) {
        void* fn = i == 3 ? b.fn : a.fn;
        const double want = i == 3 ? 2000.0 + 12000.0 : 2000.0 + 11000.0;
        callers.emplace_back([&stop, &wrong, &calls, &started, fn, want] {
            bool first = true;
            while (!stop.load(std::memory_order_relaxed)) {
                if (ddotThrough(fn, LP64, 2000) != want) { wrong.fetch_add(1, std::memory_order_relaxed); }
                calls.fetch_add(1, std::memory_order_relaxed);
                if (first) {
                    started.fetch_add(1);
                    first = false;
                }
            }
        });
    }
    // Start gate: see waitFor. Every caller started means calls on
    // both pointers.
    const bool all_started = waitFor([&] { return started.load() == kCallers; });
    for (int i = 0; all_started && i < 400; ++i) {
        REQUIRE(table.swap(fortranFx(i % 2 == 0 ? FORTRAN_PROVIDER_BLAS_B : FORTRAN_PROVIDER_BLAS_A, LP64)).has_value());
        std::this_thread::yield();
    }
    const int after = calls.load(std::memory_order_relaxed);
    const bool called_after = all_started && waitFor([&] { return calls.load(std::memory_order_relaxed) != after; });
    stop = true;
    for (auto& t : callers) {
        t.join();
    }
    INFO("calls: " << calls.load() << ", callers started: " << started.load());
    CHECK(all_started);  // every caller, on both pointers, was calling before the first Swap
    CHECK(called_after); // and a call finished after the last
    CHECK(wrong.load() == 0);
}

TEST_CASE("A full pool refuses a CBLAS lookup with BLASIUS_STATUS_UNSUPPORTED and one Warning, as for LAPACKE",
          "[adapter_route][cblas][lookup][pin]") {
    REQUIRE_PIN_SLOTS();
    detail::setAdapterPinLimit(1);
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64)).has_value());
    LogCapture log;
    const auto a = table.lookup("cblas_ddot", LP64);
    REQUIRE(a.status == Status::Ok); // takes the one slot
    for (int i = 0; i < 3; ++i) {
        const auto b = table.lookupNamed(fortranFx(FORTRAN_PROVIDER_BLAS_B, LP64), "cblas_ddot");
        CHECK(b.status == Status::Unsupported);
        CHECK(b.fn == nullptr);
        CHECK(b.detail.find("CBLAS Adapter") != std::string::npos);
        CHECK(b.detail.find("pinned Adapter entry slots") != std::string::npos);
    }
    const auto text = log.text();
    INFO(text);
    CHECK(count(text, "[warning]") == 1);
    CHECK(text.find(FORTRAN_PROVIDER_BLAS_B) != std::string::npos);
    CHECK(text.find("is served by the CBLAS Adapter") != std::string::npos);
    // Calls through the stubs are unaffected, and A's identity keeps its slot.
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_B, LP64)).has_value());
    CHECK(ddot(LP64) == 3.0 + 12000.0);
    CHECK(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64), "cblas_ddot").fn == a.fn);
}

// ------------------------------------------------------------ parameter errors (docs/FAILURES.md)

TEST_CASE("A bad enum argument through the Adapter is logged at Error, as the CBLAS call numbers it, and the call returns",
          "[adapter_route][cblas][errors]") {
    REQUIRE_PIN_SLOTS();
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_BLAS_A, LP64)).has_value());
    const auto gemv = table.lookup("cblas_dgemv", LP64);
    REQUIRE(gemv.status == Status::Ok);
    using dgemv_t = void(int, int, int, int, double, const double*, int, const double*, int, double, double*, int);
    const double a[1] = {1.0};
    double y[1] = {5.0};
    LogCapture log;
    reinterpret_cast<dgemv_t*>(gemv.fn)(999, 111, 1, 1, 1.0, a, 1, a, 1, 0.0, y, 1); // layout 999 is no layout
    const auto text = log.text();
    INFO(text);
    CHECK(text.find("parameter 1 to routine cblas_dgemv was incorrect") != std::string::npos);
    CHECK(text.find("[error]") != std::string::npos);
    CHECK(y[0] == 5.0); // the provider was never reached
}

// ------------------------------------------------------------ Gaps through the Adapter over the baseline

namespace {

/** @brief A Fortran-BLAS-only baseline (fixture `lib`), `cblas` as given. */
std::vector<cfg::ProviderConfig> fortranBlasBaseline(const char* lib, cfg::IndexWidth width, cfg::CblasSource source) {
    return {fortranFx(lib, width, source)};
}
std::vector<cfg::ProviderConfig> baselineAuto(cfg::IndexWidth width) {
    return fortranBlasBaseline(FORTRAN_PROVIDER_BLAS_B, width, cfg::CblasSource::Auto);
}
std::vector<cfg::ProviderConfig> baselineAdapter(cfg::IndexWidth width) {
    return fortranBlasBaseline(FORTRAN_PROVIDER_BLAS_B, width, cfg::CblasSource::Adapter);
}
std::vector<cfg::ProviderConfig> baselineNative(cfg::IndexWidth width) {
    return fortranBlasBaseline(FORTRAN_PROVIDER_BLAS_B, width, cfg::CblasSource::Native);
}
std::vector<cfg::ProviderConfig> baselineOther(cfg::IndexWidth width) {
    return fortranBlasBaseline(FORTRAN_PROVIDER_BLAS_A, width, cfg::CblasSource::Auto);
}

/** @brief An Active provider that serves no CBLAS: every CBLAS routine is a Gap. */
cfg::ProviderConfig noCblas(cfg::IndexWidth width) { return fortranFx(FORTRAN_PROVIDER_A, width, cfg::CblasSource::Native); }

} // namespace

TEST_CASE("A CBLAS Gap runs on a Fortran-BLAS-only baseline through the Adapter, under cblas=adapter and auto",
          "[adapter_route][cblas][baseline_adapter]") {
    REQUIRE_PIN_SLOTS();
    using source_t = std::vector<cfg::ProviderConfig> (*)(cfg::IndexWidth);
    for (const source_t source : {&baselineAdapter, &baselineAuto}) {
        for (const auto width : {LP64, ILP64}) {
            INFO((width == ILP64 ? "ILP64" : "LP64"));
            DispatchTable table;
            table.setBaselineSource(source);
            LogCapture log;
            REQUIRE(table.swap(noCblas(width)).has_value());
            const auto route = table.routeOf("cblas_ddot", width);
            REQUIRE(route.has_value());
            CHECK(blasius::test::required(route).route == Route::BaselineAdapter);
            CHECK(blasius::test::required(route).provider == FORTRAN_PROVIDER_BLAS_B);

            const auto fn = table.lookup("cblas_ddot", width);
            REQUIRE(fn.status == Status::Ok);
            CHECK(ddotThrough(fn.fn, width) == 3.0 + 12000.0); // the baseline's Fortran ddot ran, through the Adapter
            const auto text = log.text();
            INFO(text);
            CHECK(count(text, "through the CBLAS Adapter") == 1);
            CHECK(text.find(FORTRAN_PROVIDER_BLAS_B) != std::string::npos);
            CHECK(table.lookup("cblas_ddot", width).fn == fn.fn); // the entry is filled for good
            CHECK(count(log.text(), "through the CBLAS Adapter") == 1);

            const auto report = table.coverage(Surface::Cblas, width);
            CHECK(report.baseline_provider == FORTRAN_PROVIDER_BLAS_B);
            CHECK(report.adapter_count == 0);
            std::size_t via_baseline = 0;
            for (const auto& g : report.gaps) {
                via_baseline += g.route == Route::BaselineAdapter ? 1 : 0;
            }
            CHECK(via_baseline == adapterBuiltCblas());
        }
    }
}

TEST_CASE("cblas=native on a Fortran-BLAS-only baseline warns at open and leaves the CBLAS Gap Unserved",
          "[adapter_route][cblas][baseline_adapter]") {
    DispatchTable table;
    table.setBaselineSource(&baselineNative);
    LogCapture log;
    REQUIRE(table.swap(noCblas(LP64)).has_value());
    CHECK(blasius::test::required(table.routeOf("cblas_ddot", LP64)).route == Route::Unserved);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 0);
    const auto text = log.text();
    INFO(text);
    CHECK(count(text, "baseline provider '" FORTRAN_PROVIDER_BLAS_B "' (lp64) serves no CBLAS (cblas=native: no fxf_cblas_ddot)") == 1);
    CHECK(count(text, "the CBLAS Gaps of the active provider are Unserved") == 1);
}

#if defined(__unix__) || defined(__APPLE__)
TEST_CASE("An Unserved CBLAS Gap on a cblas=native baseline logs and aborts, naming both providers",
          "[adapter_route][cblas][baseline_adapter][death]") {
    int fds[2];
    REQUIRE(pipe(fds) == 0);
    std::fflush(nullptr);
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        blasius_test_no_core_dumps();
        std::signal(SIGABRT, SIG_DFL); // not Catch's handler: the parent reads the signal itself
        close(fds[0]);
        dup2(fds[1], 2);
        auto& table = DispatchTable::instance();
        table.setBaselineSource(&baselineNative);
        (void)table.swap(noCblas(LP64));
        (void)ddot(LP64);
        _exit(0); // survived: the parent sees a normal exit
    }
    close(fds[1]);
    std::string output;
    char buf[512];
    while (auto n = read(fds[0], buf, sizeof buf)) {
        if (n < 0) { break; }
        output.append(buf, static_cast<std::size_t>(n));
    }
    close(fds[0]);
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    INFO(output);
    CHECK((WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT));
    CHECK(output.find("[error]") != std::string::npos);
    CHECK(output.find("cblas_ddot") != std::string::npos);
    CHECK(output.find(FORTRAN_PROVIDER_A) != std::string::npos);
    CHECK(output.find(FORTRAN_PROVIDER_BLAS_B) != std::string::npos);
}
#endif

TEST_CASE("A full pool leaves a baseline's CBLAS Gap Unserved, with one Warning naming the baseline",
          "[adapter_route][cblas][baseline_adapter][pin]") {
    REQUIRE_PIN_SLOTS();
    detail::setAdapterPinLimit(0); // the test hook for a K=0 build
    DispatchTable table;
    table.setBaselineSource(&baselineAuto);
    LogCapture log;
    REQUIRE(table.swap(noCblas(LP64)).has_value());
    CHECK(table.lookup("cblas_ddot", LP64).fn == nullptr);
    CHECK(table.lookup("cblas_daxpy", LP64).fn == nullptr);
    const auto text = log.text();
    INFO(text);
    CHECK(count(text, "pinned Adapter entry slots") == 1);
    CHECK(text.find("the baseline provider '" FORTRAN_PROVIDER_BLAS_B "'") != std::string::npos);
    CHECK(text.find("through the CBLAS Adapter") != std::string::npos);
    CHECK(text.find("BLASIUS_ADAPTER_PIN_SLOTS") != std::string::npos);
}

TEST_CASE("Changing baseline= after resolution leaves old CBLAS entries on the old baseline while other threads call",
          "[adapter_route][cblas][baseline_adapter][race]") {
    REQUIRE_PIN_SLOTS();
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&baselineAuto);
    REQUIRE(table.swap(noCblas(LP64)).has_value());
    REQUIRE(ddot(LP64) == 3.0 + 12000.0); // ddot's entry is now on baseline B

    constexpr int kCallers = 3;
    std::atomic<bool> stop{false};
    std::atomic<int> wrong{0};
    std::atomic<int> calls{0};
    std::atomic<int> started{0}; // callers that have finished a first call
    std::vector<std::thread> callers;
    callers.reserve(kCallers);
    for (int i = 0; i < kCallers; ++i) {
        callers.emplace_back([&] {
            bool first = true;
            while (!stop.load(std::memory_order_relaxed)) {
                if (ddot(LP64) != 3.0 + 12000.0) { wrong.fetch_add(1, std::memory_order_relaxed); }
                calls.fetch_add(1, std::memory_order_relaxed);
                if (first) {
                    started.fetch_add(1);
                    first = false;
                }
            }
        });
    }

    // Start gate: see waitFor.
    const bool all_started = waitFor([&] { return started.load() == kCallers; });
    for (int i = 0; all_started && i < 200; ++i) {
        table.setBaselineSource(i % 2 == 0 ? &baselineOther : &baselineAuto);
        std::this_thread::yield();
    }
    // A routine first called after the change goes to the new baseline.
    table.setBaselineSource(&baselineOther);
    CHECK(daxpy(LP64) == 110.0 + 6.0);
    const int seen = calls.load(std::memory_order_relaxed);
    const bool called_after = all_started && waitFor([&] { return calls.load(std::memory_order_relaxed) != seen; });
    stop = true;
    for (auto& t : callers) {
        t.join();
    }
    INFO("calls: " << calls.load() << ", callers started: " << started.load());
    CHECK(all_started);       // every caller was calling before the first change
    CHECK(called_after);      // and a call finished after the last
    CHECK(wrong.load() == 0); // ddot kept running on the old baseline, whatever baseline= became
    CHECK(ddot(LP64) == 3.0 + 12000.0);
}

#ifdef __linux__
TEST_CASE("The mkl preset reads COMPLEX results as libmkl_rt returns them (opt-in)", "[adapter_route][cblas][system]") {
    // BLASIUS_TEST_MKL_LIB names libmkl_rt. A wrong convention shifts every argument and crashes.
    const char* lib = blasius::test::secure_env("BLASIUS_TEST_MKL_LIB");
    if (lib == nullptr) { SKIP("BLASIUS_TEST_MKL_LIB names no libmkl_rt"); }
    if (blasius::test::secure_env("MKL_INTERFACE_LAYER") != nullptr) {
        SKIP("MKL_INTERFACE_LAYER is set; the preset describes the default layer");
    }
    auto& table = DispatchTable::instance();
    for (const auto width : {LP64, ILP64}) {
        auto mkl = test::presetConfig("mkl", width, lib);
        mkl.cblas = cfg::CblasSource::Adapter;
        REQUIRE(table.swap(mkl).has_value());
        REQUIRE(blasius::test::required(table.routeOf("cblas_zdotc_sub", width)).route == Route::Adapter);
    }

    // conj(1+2i)(5+6i) + conj(3+4i)(7+8i) = 70 - 8i; unconjugated, -18 + 68i.
    using pair = std::array<double, 2>;
    const std::array<double, 4> x{1.0, 2.0, 3.0, 4.0};
    const std::array<double, 4> y{5.0, 6.0, 7.0, 8.0};
    pair r{};
    cblas_zdotc_sub(2, x.data(), 1, y.data(), 1, r.data());
    CHECK(r == pair{70.0, -8.0});
    cblas_zdotu_sub_64(2, x.data(), 1, y.data(), 1, r.data());
    CHECK(r == pair{-18.0, 68.0});
}
#endif
