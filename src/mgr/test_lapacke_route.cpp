// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_lapacke_route.cpp
 * @brief LAPACKE routed through the Adapter: the per-provider
 *        `lapacke = auto | native | adapter` field, composite entries and
 *        their Swap safety, pinned Adapter entries for lookups, a
 *        provider that serves no LAPACKE, the `nancheck`
 *        field and LAPACKE_set_nancheck / LAPACKE_get_nancheck, coverage
 *        route `adapter`, and the Accelerate preset's `lapacke = auto`.
 *
 * Fixtures (test_fortran_provider.c): Fortran-only providers tagged 1
 * and 2, one tagged 3 that also has native LAPACKE_dgesv (77), and one
 * tagged 4 under Accelerate's `$NEWLAPACK` Fortran mangling; the Gap
 * baseline fixture (`fxb_`, LAPACKE_dgesv returns 200) serves Gaps.
 *
 * Cases that call through the stubs use the process-wide table, so
 * ctest runs each case in its own process. Under ThreadSanitizer, for
 * the Swap race: `ctest --preset tsan -L adapter_route`.
 */
// The tests spell their 64-bit indices `long long`.
#define BLASIUS_INT64 long long
#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <dlfcn.h>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "blasius/blasius.h"
#include "configuration.hpp"
#include "dispatch_table.hpp"
#include "lapacke_adapter.hpp"
#include "registry.hpp"
#include "test_helpers.hpp"

using namespace blasius;
namespace cfg = blasius::config;

#ifndef FORTRAN_PROVIDER_A
#error "FORTRAN_PROVIDER_A/B/NATIVE/ACCELERATE and GAP_BASELINE_LIB must name the fixture libraries"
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

/**
 * @brief A fixture under the `fxf_` Symbol mangling (Fortran: `fxf_<name>_`, ILP64
 *        `fxf_<name>_64_`).
 */
cfg::ProviderConfig fortranFx(const char* lib, cfg::IndexWidth width, cfg::LapackeSource source = cfg::LapackeSource::Auto) {
    return {.lib_path = lib, .prefix = "fxf_", .suffix = width == ILP64 ? "64_" : "", .index_width = width, .lapacke = source};
}

std::vector<cfg::ProviderConfig> gapBaseline(cfg::IndexWidth width) {
    return {
        {.lib_path = GAP_BASELINE_LIB, .prefix = "fxb_", .suffix = width == ILP64 ? "64_" : "", .index_width = width},
    };
}

std::vector<cfg::ProviderConfig> nativeFxBaseline(cfg::IndexWidth width) {
    return {fortranFx(FORTRAN_PROVIDER_NATIVE, width, cfg::LapackeSource::Native)};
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

/**
 * @brief LAPACKE_dgesv through the stub of `width` on a 2x2 system: its return value, with b[0] (10
 *        * tag when the Adapter's Fortran dgesv ran) in `b0`.
 */
long long dgesv(cfg::IndexWidth width, double& b0, double a00 = 1.0) {
    double a[4] = {a00, 0.0, 0.0, 1.0};
    double b[2] = {1.0, 1.0};
    long long r = 0;
    if (width == ILP64) {
        long long ipiv[2] = {};
        r = LAPACKE_dgesv_64(kColMajor, 2, 1, a, 2, ipiv, b, 2);
    } else {
        int ipiv[2] = {};
        r = LAPACKE_dgesv(kColMajor, 2, 1, a, 2, ipiv, b, 2);
    }
    b0 = b[0];
    return r;
}

/**
 * @brief s[0] of a 2x2 LAPACKE_dgesdd through the LP64 stub: the tag of the provider that ran both
 *        its workspace query and its compute, or -1 when they ran on two different providers.
 */
double dgesddTag() {
    double a[4] = {1.0, 0.0, 0.0, 1.0};
    double s[2] = {0.0, 0.0};
    double u[1] = {};
    double vt[1] = {};
    const int info = LAPACKE_dgesdd(kColMajor, 'N', 2, 2, a, 2, s, u, 1, vt, 1);
    return info == 0 ? s[0] : -100.0 - info;
}

/** @brief Dispatched LAPACKE routines the Adapter builds. */
std::size_t adapterBuiltRoutines() {
    std::size_t n = 0;
    for (std::size_t i = 0; i < detail::kDenseRoutineCount; ++i) {
        const auto r = static_cast<detail::DenseRoutine>(i);
        const std::string_view name = detail::routineName(r);
        if (name.starts_with("LAPACKE_") && !detail::servedByBlasius(r) && lapacke_adapter::builds(name)) { ++n; }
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

// ------------------------------------------------------------ the Adapter route

TEST_CASE("A provider with Fortran LAPACK only serves LAPACKE through the Adapter", "[adapter_route]") {
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&gapBaseline);
    for (const auto width : {LP64, ILP64}) {
        // `auto` is the default for a provider loaded by path: no flag set.
        REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, width)).has_value());

        // Coverage: every routine the Adapter builds is served by it, nothing natively.
        const auto report = table.coverage(Surface::Lapacke, width);
        REQUIRE(report.active);
        CHECK(report.native_count == 0);
        CHECK(report.adapter_count == adapterBuiltRoutines());
        CHECK(report.adapter_count > 2400);
        CHECK(report.native_count + report.adapter_count + report.gaps.size() == report.routine_count);
        for (const auto& g : report.gaps) {
            INFO(g.routine);
            CHECK_FALSE(lapacke_adapter::builds(g.routine));
        }
        const auto route = table.routeOf("LAPACKE_dgesdd_work", width);
        REQUIRE(route.has_value());
        CHECK(blasius::test::required(route).route == Route::Adapter);
        CHECK(blasius::test::required(route).provider == FORTRAN_PROVIDER_A);
        CHECK(table.routeOf("LAPACKE_set_nancheck", width) == std::nullopt); // BLASius's own
    }

    // Calls through the public stubs land on the fixture's Fortran routines.
    double b0 = 0;
    REQUIRE(dgesv(LP64, b0) == 0);
    CHECK(b0 == 10.0);
    REQUIRE(dgesv(ILP64, b0) == 0);
    CHECK(b0 == 10.0);
    {
        double a[4] = {1, 2, 3, 4};
        double b[2] = {1, 1};
        int ipiv[2] = {};
        CHECK(LAPACKE_dgesv_work(kColMajor, 2, 1, a, 2, ipiv, b, 2) == 0);
        CHECK(b[0] == 10.0);
        CHECK(LAPACKE_dgetrf(kColMajor, 2, 2, a, 2, ipiv) == 0);
        CHECK(a[0] == 1.0);
        CHECK(LAPACKE_dlange(kColMajor, 'M', 2, 2, a, 2) == 1.0);
        const float af[4] = {1, 2, 3, 4};
        CHECK(LAPACKE_slange(kColMajor, 'M', 2, 2, af, 2) == 1.5F);
        long long ipiv64[2] = {};
        CHECK(LAPACKE_dgetrf_64(kColMajor, 2, 2, a, 2, ipiv64) == 0);
        CHECK(LAPACKE_dlange_64(kColMajor, 'M', 2, 2, a, 2) == 1.0);
    }
    CHECK(dgesddTag() == 1.0);
}

TEST_CASE("lapacke=native on a Fortran-only provider makes its LAPACKE Gaps to the baseline", "[adapter_route]") {
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&gapBaseline);
    {
        LogCapture log;
        REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64, cfg::LapackeSource::Native)).has_value());
        // Not a Swap failure: one Warning that it serves no LAPACKE.
        CHECK(count(log.text(), "serves no LAPACKE") == 1);
    }

    const auto report = table.coverage(Surface::Lapacke, LP64);
    CHECK(report.native_count == 0);
    CHECK(report.adapter_count == 0);
    CHECK(report.gaps.size() == report.routine_count);
    CHECK(blasius::test::required(table.routeOf("LAPACKE_dgesv", LP64)).route == Route::GapBaseline);
    CHECK(blasius::test::required(table.routeOf("LAPACKE_dgesv", LP64)).provider == GAP_BASELINE_LIB);

    double b0 = 0;
    CHECK(dgesv(LP64, b0) == 200); // the Gap baseline fixture's LAPACKE_dgesv
    CHECK(b0 == 1.0);              // the Adapter never ran

    // The same library under `auto` is another provider identity: the Adapter serves it.
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    CHECK(dgesv(LP64, b0) == 0);
    CHECK(b0 == 10.0);
}

TEST_CASE("lapacke=adapter is used even where native LAPACKE exists", "[adapter_route]") {
    auto& table = DispatchTable::instance();
    double b0 = 0;

    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_NATIVE, LP64)).has_value()); // auto: native first
    CHECK(blasius::test::required(table.routeOf("LAPACKE_dgesv", LP64)).route == Route::Native);
    CHECK(dgesv(LP64, b0) == 77);
    CHECK(blasius::test::required(table.routeOf("LAPACKE_dgetrf", LP64)).route == Route::Adapter); // no native dgetrf

    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_NATIVE, LP64, cfg::LapackeSource::Adapter)).has_value());
    CHECK(blasius::test::required(table.routeOf("LAPACKE_dgesv", LP64)).route == Route::Adapter);
    CHECK(dgesv(LP64, b0) == 0);
    CHECK(b0 == 30.0);

    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_NATIVE, LP64, cfg::LapackeSource::Native)).has_value());
    CHECK(blasius::test::required(table.routeOf("LAPACKE_dgesv", LP64)).route == Route::Native);
    CHECK(dgesv(LP64, b0) == 77);
}

TEST_CASE("lapacke is set from every configuration source", "[adapter_route][config]") {
    const std::string lib = FORTRAN_PROVIDER_A;
    const auto routeWith = [](FakeProcess& p, const std::function<void(Configuration&)>& code = {}) {
        cfg::resolver r{p.options()};
        DispatchTable dense{r};
        sparse::SparseSlots sparse{r};
        Configuration conf{r, dense, sparse};
        dense.setBaselineSource(&gapBaseline);
        if (code) { code(conf); }
        REQUIRE(dense.loadDefaultProvider(LP64).has_value());
        REQUIRE(dense.slotInfo(LP64).library_path == FORTRAN_PROVIDER_A);
        return dense.routeOf("LAPACKE_dgesv", LP64)->route;
    };

    SECTION("unstated: auto") {
        FakeProcess p;
        p.env["BLASIUS_DENSE_LP64_PROVIDER"] = lib + ",prefix=fxf_";
        CHECK(routeWith(p) == Route::Adapter);
    }
    SECTION("environment") {
        FakeProcess p;
        p.env["BLASIUS_DENSE_LP64_PROVIDER"] = lib + ",prefix=fxf_,lapacke=native";
        CHECK(routeWith(p) == Route::GapBaseline);
    }
    SECTION("config file") {
        FakeProcess p;
        p.env["BLASIUS_CONFIG"] = "/fake/blasius.toml";
        p.files["/fake/blasius.toml"] = "dense.lp64.provider = \"" + lib + ",prefix=fxf_,lapacke=native\"\n";
        CHECK(routeWith(p) == Route::GapBaseline);
    }
    SECTION("Consumer default and Application override, in code") {
        for (const auto t : {cfg::tier::consumer_default, cfg::tier::application}) {
            FakeProcess p;
            const auto text = lib + ",prefix=fxf_,lapacke=native";
            std::string storage;
            const auto parsed = provider_spec::parse(text, storage);
            REQUIRE(parsed.has_value());
            const provider_spec& spec = *parsed;
            CHECK(routeWith(p, [&](Configuration& c) { REQUIRE(c.provider(t, cfg::slot::dense_lp64, spec).code == status::ok); }) ==
                  Route::GapBaseline);
        }
    }
    SECTION("a higher source's identity wins whole, lapacke included") {
        FakeProcess p;
        p.env["BLASIUS_DENSE_LP64_PROVIDER"] = lib + ",prefix=fxf_";
        p.env["BLASIUS_CONFIG"] = "/fake/blasius.toml";
        p.files["/fake/blasius.toml"] = "dense.lp64.provider = \"" + lib + ",prefix=fxf_,lapacke=native\"\n";
        CHECK(routeWith(p) == Route::Adapter);
    }
}

// ------------------------------------------------------------ composite entries and Swap

TEST_CASE("A workspace query and its compute stay on one provider while another thread Swaps", "[adapter_route][race]") {
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    REQUIRE(dgesddTag() == 1.0);

    constexpr int kCallers = 4;
    std::atomic<bool> stop{false};
    std::atomic<int> split{0};
    std::atomic<int> other{0};
    std::atomic<int> seen[3] = {};
    std::atomic<int> calls{0};
    std::atomic<int> started{0}; // callers that have finished a first call
    std::vector<std::thread> callers;
    callers.reserve(kCallers);
    for (int i = 0; i < kCallers; ++i) {
        callers.emplace_back([&] {
            bool first = true;
            while (!stop.load(std::memory_order_relaxed)) {
                const double tag = dgesddTag();
                if (tag == 1.0 || tag == 2.0) {
                    seen[static_cast<int>(tag)].fetch_add(1, std::memory_order_relaxed);
                } else if (tag == -1.0) {
                    split.fetch_add(1, std::memory_order_relaxed);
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
        REQUIRE(table.swap(fortranFx(i % 2 == 0 ? FORTRAN_PROVIDER_B : FORTRAN_PROVIDER_A, LP64)).has_value());
        std::this_thread::yield();
    }
    const int after = calls.load(std::memory_order_relaxed);
    const bool called_after = all_started && waitFor([&] { return calls.load(std::memory_order_relaxed) != after; });
    stop = true;
    for (auto& t : callers) {
        t.join();
    }

    INFO("calls on A: " << seen[1].load() << ", on B: " << seen[2].load() << ", callers started: " << started.load());
    CHECK(all_started);       // every caller was calling before the first Swap
    CHECK(called_after);      // and a call finished after the last
    CHECK(split.load() == 0); // never a query on one provider and the compute on the other
    CHECK(other.load() == 0);
}

TEST_CASE("A composite entry runs on the provider that is Active when it is entered", "[adapter_route][swap]") {
    auto& table = DispatchTable::instance();
    // The stub's entry on A is the composite; after a Swap to the native
    // provider the composite, entered later, calls that provider's own entry.
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    double b0 = 0;
    REQUIRE(dgesv(LP64, b0) == 0);
    void* composite = detail::compositeEntry(LP64, detail::DenseRoutine::LAPACKE_dgesv);
    REQUIRE(composite != nullptr);

    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_NATIVE, LP64)).has_value());
    using dgesv_t = int(int, int, int, double*, int, int*, double*, int);
    double a[4] = {1, 0, 0, 1};
    double b[2] = {1, 1};
    int ipiv[2] = {};
    CHECK(reinterpret_cast<dgesv_t*>(composite)(kColMajor, 2, 1, a, 2, ipiv, b, 2) == 77);

    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_B, LP64)).has_value());
    CHECK(reinterpret_cast<dgesv_t*>(composite)(kColMajor, 2, 1, a, 2, ipiv, b, 2) == 0);
    CHECK(b[0] == 20.0);
}

// ------------------------------------------------------------ pinned Adapter entries (lookups)

namespace {

using dgesv32_t = int(int, int, int, double*, int, int*, double*, int);
using dgesv64_t = long long(int, long long, long long, double*, long long, long long*, double*, long long);
using dgesdd32_t = int(int, char, int, int, double*, int, double*, double*, int, double*, int);

/**
 * @brief b[0] of a 2x2 LAPACKE_dgesv through `fn`, a looked-up entry of `width`: 10 * the tag of
 *        the provider whose Fortran dgesv ran.
 */
double dgesvThrough(void* fn, cfg::IndexWidth width) {
    double a[4] = {1.0, 0.0, 0.0, 1.0};
    double b[2] = {1.0, 1.0};
    long long info = -1;
    if (width == ILP64) {
        long long ipiv[2] = {};
        info = reinterpret_cast<dgesv64_t*>(fn)(kColMajor, 2, 1, a, 2, ipiv, b, 2);
    } else {
        int ipiv[2] = {};
        info = reinterpret_cast<dgesv32_t*>(fn)(kColMajor, 2, 1, a, 2, ipiv, b, 2);
    }
    return info == 0 ? b[0] : -1000.0 - static_cast<double>(info);
}

/**
 * @brief As dgesddTag(), through `fn`, a looked-up LP64 LAPACKE_dgesdd: the tag of the provider
 *        that ran both the workspace query and the compute, -1 when they ran on two providers.
 */
double dgesddThrough(void* fn) {
    double a[4] = {1.0, 0.0, 0.0, 1.0};
    double s[2] = {0.0, 0.0};
    double u[1] = {};
    double vt[1] = {};
    const int info = reinterpret_cast<dgesdd32_t*>(fn)(kColMajor, 'N', 2, 2, a, 2, s, u, 1, vt, 1);
    return info == 0 ? s[0] : -100.0 - info;
}

/** @brief The exported stub for LAPACKE_dgesv at `width`. */
void* dgesvStub(cfg::IndexWidth width) {
    return width == ILP64 ? reinterpret_cast<void*>(&LAPACKE_dgesv_64) : reinterpret_cast<void*>(&LAPACKE_dgesv);
}

} // namespace

/**
 * @brief The pool cases need slots; a BLASIUS_ADAPTER_PIN_SLOTS=0 build runs the refusal case only.
 */
#define REQUIRE_PIN_SLOTS()                                                                         \
    do {                                                                                            \
        if (detail::adapterPinSlots() == 0) { SKIP("this build has BLASIUS_ADAPTER_PIN_SLOTS=0"); } \
    } while (false)

TEST_CASE("Spec and named lookup of an Adapter route return a pinned entry at both widths", "[adapter_route][lookup][pin]") {
    REQUIRE_PIN_SLOTS();
    auto& table = DispatchTable::instance();
    for (const auto width : {LP64, ILP64}) {
        INFO((width == ILP64 ? "ILP64" : "LP64"));
        REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, width)).has_value());
        const auto a = table.lookup("LAPACKE_dgesv", width);
        REQUIRE(a.status == Status::Ok);
        REQUIRE(a.fn != nullptr);
        // Neither the composite (which follows Swap) nor the stub.
        CHECK(a.fn != detail::compositeEntry(width, detail::DenseRoutine::LAPACKE_dgesv));
        CHECK(a.fn != dgesvStub(width));
        CHECK(dgesvThrough(a.fn, width) == 10.0);
        // A second lookup of the same provider is the same pointer.
        CHECK(table.lookup("LAPACKE_dgesv", width).fn == a.fn);
        CHECK(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_A, width), "LAPACKE_dgesv").fn == a.fn);

        // Named lookup of B: B's own pinned entry.
        const auto b = table.lookupNamed(fortranFx(FORTRAN_PROVIDER_B, width), "LAPACKE_dgesv");
        REQUIRE(b.status == Status::Ok);
        CHECK(b.fn != a.fn);
        CHECK(dgesvThrough(b.fn, width) == 20.0);
        CHECK(dgesvThrough(a.fn, width) == 10.0);
        CHECK(detail::adapterPinSlotsUsed(width) == 2);
    }
    // The pointers stay pinned once the other provider is Active.
    const void* a32 = table.lookup("LAPACKE_dgesv", LP64).fn;
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_B, LP64)).has_value());
    CHECK(dgesvThrough(const_cast<void*>(a32), LP64) == 10.0);
    double b0 = 0;
    REQUIRE(dgesv(LP64, b0) == 0);
    CHECK(b0 == 20.0); // the stub follows the Swap
}

TEST_CASE("A pinned entry keeps a workspace query and its compute on its provider while another thread Swaps",
          "[adapter_route][race][pin]") {
    REQUIRE_PIN_SLOTS();
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    const auto a = table.lookup("LAPACKE_dgesdd", LP64);
    REQUIRE(a.status == Status::Ok);
    const auto b = table.lookupNamed(fortranFx(FORTRAN_PROVIDER_B, LP64), "LAPACKE_dgesdd");
    REQUIRE(b.status == Status::Ok);
    REQUIRE(dgesddThrough(a.fn) == 1.0);
    REQUIRE(dgesddThrough(b.fn) == 2.0);

    constexpr int kCallers = 4;
    std::atomic<bool> stop{false};
    std::atomic<int> calls_a{0};
    std::atomic<int> calls_b{0};
    std::atomic<int> wrong{0};
    std::atomic<int> started{0}; // callers that have finished a first call
    std::vector<std::thread> callers;
    callers.reserve(kCallers);
    for (int i = 0; i < kCallers; ++i) {
        // Three threads on A's pointer, one on B's.
        void* fn = i == 3 ? b.fn : a.fn;
        const double want = i == 3 ? 2.0 : 1.0;
        auto& calls = i == 3 ? calls_b : calls_a;
        callers.emplace_back([&stop, &wrong, &calls, &started, fn, want] {
            bool first = true;
            while (!stop.load(std::memory_order_relaxed)) {
                if (dgesddThrough(fn) != want) { wrong.fetch_add(1, std::memory_order_relaxed); }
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
    const auto total = [&] { return calls_a.load(std::memory_order_relaxed) + calls_b.load(std::memory_order_relaxed); };
    const bool all_started = waitFor([&] { return started.load() == kCallers; });
    for (int i = 0; all_started && i < 400; ++i) {
        REQUIRE(table.swap(fortranFx(i % 2 == 0 ? FORTRAN_PROVIDER_B : FORTRAN_PROVIDER_A, LP64)).has_value());
        std::this_thread::yield();
    }
    const int after = total();
    const bool called_after = all_started && waitFor([&] { return total() != after; });
    stop = true;
    for (auto& t : callers) {
        t.join();
    }

    INFO("calls through A's pointer: " << calls_a.load() << ", through B's: " << calls_b.load() << ", callers started: " << started.load());
    CHECK(all_started);       // every caller, on both pointers, was calling before the first Swap
    CHECK(called_after);      // and a call finished after the last
    CHECK(wrong.load() == 0); // every call through A's pointer ran on A, query and compute alike
}

TEST_CASE("Named lookup of B while A is Active runs on B and publishes nothing", "[adapter_route][lookup][pin]") {
    REQUIRE_PIN_SLOTS();
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    const auto swaps = table.slotInfo(LP64).swap_count;

    const auto b = table.lookupNamed(fortranFx(FORTRAN_PROVIDER_B, LP64), "LAPACKE_dgesv");
    REQUIRE(b.status == Status::Ok);
    CHECK(dgesvThrough(b.fn, LP64) == 20.0);

    CHECK(table.slotInfo(LP64).library_path == FORTRAN_PROVIDER_A); // A stays Active
    CHECK(table.slotInfo(LP64).swap_count == swaps);                // and the Swap counter doesn't move
    double b0 = 0;
    REQUIRE(dgesv(LP64, b0) == 0);
    CHECK(b0 == 10.0);
}

TEST_CASE("Swapping A to B and back to A, a lookup returns the same pinned pointer and no new slot", "[adapter_route][lookup][pin]") {
    REQUIRE_PIN_SLOTS();
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    const void* first = table.lookup("LAPACKE_dgesv", LP64).fn;
    REQUIRE(first != nullptr);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 1);

    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_B, LP64)).has_value());
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    CHECK(table.lookup("LAPACKE_dgesv", LP64).fn == first);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 1);

    // The identity is (resolved library path, Fortran Symbol mangling,
    // Fortran return convention, width): the same library under lapacke=adapter is another provider
    // table, but the same slot, so the same pointer.
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64, cfg::LapackeSource::Adapter)).has_value());
    CHECK(table.lookup("LAPACKE_dgesv", LP64).fn == first);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 1);
    // Every routine of one identity shares its slot.
    const auto dgetrf = table.lookup("LAPACKE_dgetrf", LP64);
    REQUIRE(dgetrf.status == Status::Ok);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 1);
}

// ------------------------------------------------------------ the Fortran return convention

namespace {

/**
 * @brief LAPACKE_slange of a 2x2 matrix through `fn`, a looked-up LP64 entry: the fixture's FX_TAG
 *        + 0.5 when the Adapter read its REAL result the way the provider returns it.
 */
float slangeThrough(void* fn) {
    const float a[4] = {1, 2, 3, 4};
    return reinterpret_cast<float (*)(int, char, int, int, const float*, int)>(fn)(kColMajor, 'M', 2, 2, a, 2);
}

/** @brief The f2c fixture as a provider that states fortran_returns=f2c. */
cfg::ProviderConfig f2cFx(cfg::IndexWidth width) {
    auto c = fortranFx(FORTRAN_PROVIDER_F2C, width);
    c.fortran_returns = cfg::FortranReturns::F2c;
    return c;
}

} // namespace

TEST_CASE("Under fortran_returns=f2c the Adapter reads an f2c provider's REAL results right", "[adapter_route][fortran_returns]") {
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&gapBaseline);
    for (const auto width : {LP64, ILP64}) {
        REQUIRE(table.swap(f2cFx(width)).has_value());
    }
    const float af[4] = {1, 2, 3, 4};
    CHECK(LAPACKE_slange(kColMajor, 'M', 2, 2, af, 2) == 5.5F); // slange_ returned a double
    CHECK(LAPACKE_slange_64(kColMajor, 'M', 2, 2, af, 2) == 5.5F);
    const double ad[4] = {1, 2, 3, 4};
    CHECK(LAPACKE_dlange(kColMajor, 'M', 2, 2, ad, 2) == 5.0); // DOUBLE PRECISION: a double under every convention
    double b0 = 0;
    CHECK(dgesv(LP64, b0) == 0); // subroutines are unchanged
    CHECK(b0 == 50.0);
}

TEST_CASE("fortran_returns is set from every configuration source", "[adapter_route][fortran_returns][config]") {
    REQUIRE_PIN_SLOTS();
    const std::string lib = FORTRAN_PROVIDER_F2C;
    const auto slangeWith = [&lib](FakeProcess& p, const std::function<void(Configuration&)>& code = {}) {
        cfg::resolver r{p.options()};
        DispatchTable dense{r};
        sparse::SparseSlots sparse{r};
        Configuration conf{r, dense, sparse};
        dense.setBaselineSource(&gapBaseline);
        if (code) { code(conf); }
        REQUIRE(dense.loadDefaultProvider(LP64).has_value());
        REQUIRE(dense.slotInfo(LP64).library_path == lib);
        const auto found = dense.lookup("LAPACKE_slange", LP64);
        REQUIRE(found.status == Status::Ok);
        return slangeThrough(found.fn);
    };
    const std::string spec = lib + ",prefix=fxf_,fortran_returns=f2c";

    SECTION("environment") {
        FakeProcess p;
        p.env["BLASIUS_DENSE_LP64_PROVIDER"] = spec;
        CHECK(slangeWith(p) == 5.5F);
    }
    SECTION("config file") {
        FakeProcess p;
        p.env["BLASIUS_CONFIG"] = "/fake/blasius.toml";
        p.files["/fake/blasius.toml"] = "dense.lp64.provider = \"" + spec + "\"\n";
        CHECK(slangeWith(p) == 5.5F);
    }
    SECTION("Consumer default and Application override, in code") {
        for (const auto t : {cfg::tier::consumer_default, cfg::tier::application}) {
            FakeProcess p;
            std::string storage;
            const auto parsed = provider_spec::parse(spec, storage);
            REQUIRE(parsed.has_value());
            const provider_spec& s = *parsed;
            CHECK(slangeWith(p, [&](Configuration& c) { REQUIRE(c.provider(t, cfg::slot::dense_lp64, s).code == status::ok); }) == 5.5F);
        }
    }
}

TEST_CASE("Two specs for one library that differ only in fortran_returns get different pinned slots",
          "[adapter_route][lookup][pin][fortran_returns]") {
    REQUIRE_PIN_SLOTS();
    if (detail::adapterPinSlots() < 2) { SKIP("needs 2 pinned slots per width"); }
    auto& table = DispatchTable::instance();
    const auto gnu = fortranFx(FORTRAN_PROVIDER_F2C, LP64);
    const auto f2c = f2cFx(LP64);

    const auto as_gnu = table.lookupNamed(gnu, "LAPACKE_dgesv");
    REQUIRE(as_gnu.status == Status::Ok);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 1);
    const auto as_f2c = table.lookupNamed(f2c, "LAPACKE_dgesv");
    REQUIRE(as_f2c.status == Status::Ok);
    CHECK(as_f2c.fn != as_gnu.fn);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 2);
    CHECK(dgesvThrough(as_f2c.fn, LP64) == 50.0);

    // Each slot keeps its own convention: the f2c one reads slange right.
    const auto slange = table.lookupNamed(f2c, "LAPACKE_slange");
    REQUIRE(slange.status == Status::Ok);
    CHECK(slangeThrough(slange.fn) == 5.5F);
    // The same identity again: the same slot and pointer.
    CHECK(table.lookupNamed(f2c, "LAPACKE_dgesv").fn == as_f2c.fn);
    CHECK(table.lookupNamed(gnu, "LAPACKE_dgesv").fn == as_gnu.fn);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 2);
}

TEST_CASE("A full pool refuses a lookup with BLASIUS_STATUS_UNSUPPORTED and one Warning", "[adapter_route][lookup][pin]") {
    REQUIRE_PIN_SLOTS();
    detail::setAdapterPinLimit(1);
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    LogCapture log;
    const auto a = table.lookup("LAPACKE_dgesv", LP64);
    REQUIRE(a.status == Status::Ok); // takes the one slot
    for (int i = 0; i < 3; ++i) {
        const auto b = table.lookupNamed(fortranFx(FORTRAN_PROVIDER_B, LP64), "LAPACKE_dgesv");
        CHECK(b.status == Status::Unsupported);
        CHECK(b.fn == nullptr);
        CHECK(b.detail.find("pinned Adapter entry slots") != std::string::npos);
    }
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_B, LP64)).has_value());
    CHECK(table.lookup("LAPACKE_dgetrf", LP64).status == Status::Unsupported);
    // A's identity keeps its slot.
    CHECK(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_A, LP64), "LAPACKE_dgesv").fn == a.fn);

    const auto text = log.text();
    INFO(text);
    // One Warning for the pool; the Fortran-LAPACK-only fixtures also serve no CBLAS, which warns at each first prepare.
    CHECK(count(text, "[warning]") - count(text, "serves no CBLAS") == 1);
    CHECK(text.find(FORTRAN_PROVIDER_B) != std::string::npos);                 // names the provider
    CHECK(text.find("all 1 pinned Adapter entry slots") != std::string::npos); // and the limit
    CHECK(text.find("BLASIUS_ADAPTER_PIN_SLOTS") != std::string::npos);
    // Calls through the stubs are unaffected.
    double b0 = 0;
    REQUIRE(dgesv(LP64, b0) == 0);
    CHECK(b0 == 20.0);
}

TEST_CASE("The slot table has room for 64 slots, and only the compiled-in ones are assigned", "[adapter_route][lookup][pin]") {
    CHECK(detail::adapterPinSlotCapacity() == 64);
    CHECK(detail::adapterPinSlots() <= detail::adapterPinSlotCapacity());
    REQUIRE_PIN_SLOTS();
    // Three identities at LP64; the pool has adapterPinSlots() slots with entries.
    const std::array<cfg::ProviderConfig, 3> fx{
        fortranFx(FORTRAN_PROVIDER_A, LP64),
        fortranFx(FORTRAN_PROVIDER_B, LP64),
        fortranFx(FORTRAN_PROVIDER_NATIVE, LP64, cfg::LapackeSource::Adapter),
    };
    const auto k = static_cast<std::size_t>(detail::adapterPinSlots());
    if (k >= fx.size()) { SKIP("needs BLASIUS_ADAPTER_PIN_SLOTS below 3 to fill the pool"); }
    auto& table = DispatchTable::instance();
    LogCapture log;
    for (std::size_t i = 0; i < fx.size(); ++i) {
        INFO(fx[i].lib_path);
        const auto l = table.lookupNamed(fx[i], "LAPACKE_dgesv");
        CHECK(l.status == (i < k ? Status::Ok : Status::Unsupported));
    }
    CHECK(detail::adapterPinSlotsUsed(LP64) == static_cast<int>(k));
    // The refusal names the compiled-in count as the limit, not the table's room.
    CHECK(log.text().find("all " + std::to_string(k) + " pinned Adapter entry slots") != std::string::npos);
}

// ------------------------------------------------------------ build info

namespace {

/** @brief blasius_get_build_info's slots used at `width`; -1 when the call fails. */
int buildInfoUsed(cfg::IndexWidth width) {
    blasius_build_info b{};
    if (blasius_get_build_info(&b) != BLASIUS_STATUS_OK) { return -1; }
    return b.adapter_pin_slots_used[width == ILP64 ? BLASIUS_WIDTH_ILP64 : BLASIUS_WIDTH_LP64];
}

} // namespace

TEST_CASE("Build info counts one pinned slot per new provider identity", "[adapter_route][lookup][pin][build_info]") {
    blasius_build_info b{};
    REQUIRE(blasius_get_build_info(&b) == BLASIUS_STATUS_OK);
    CHECK(b.lapacke_adapter == 1);
    CHECK(b.adapter_pin_slots == detail::adapterPinSlots());
    CHECK(b.adapter_pin_cap == 64);
    CHECK(buildInfoUsed(LP64) == 0); // before any lookup of an Adapter route
    CHECK(buildInfoUsed(ILP64) == 0);
    REQUIRE_PIN_SLOTS();
    if (detail::adapterPinSlots() < 2) { SKIP("needs 2 pinned slots per width"); }

    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    REQUIRE(table.lookup("LAPACKE_dgesv", LP64).status == Status::Ok);
    CHECK(buildInfoUsed(LP64) == 1);
    // The same identity again, through either lookup and any routine: no new slot.
    REQUIRE(table.lookup("LAPACKE_dgesv", LP64).status == Status::Ok);
    REQUIRE(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_A, LP64), "LAPACKE_dgetrf").status == Status::Ok);
    CHECK(buildInfoUsed(LP64) == 1);
    // A second library is a new identity.
    REQUIRE(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_B, LP64), "LAPACKE_dgesv").status == Status::Ok);
    CHECK(buildInfoUsed(LP64) == 2);
    REQUIRE(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_B, LP64), "LAPACKE_dgesv").status == Status::Ok);
    CHECK(buildInfoUsed(LP64) == 2);
    // So is the same library at the other width, which has a pool of its own.
    CHECK(buildInfoUsed(ILP64) == 0);
    REQUIRE(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_A, ILP64), "LAPACKE_dgesv").status == Status::Ok);
    CHECK(buildInfoUsed(ILP64) == 1);
    CHECK(buildInfoUsed(LP64) == 2);
    // A full LP64 pool: the refusal is told apart from a 0-slot build.
    if (detail::adapterPinSlots() == 2) {
        CHECK(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_NATIVE, LP64, cfg::LapackeSource::Adapter), "LAPACKE_dgesv").status ==
              Status::Unsupported);
        REQUIRE(blasius_get_build_info(&b) == BLASIUS_STATUS_OK);
        CHECK(b.adapter_pin_slots_used[BLASIUS_WIDTH_LP64] == b.adapter_pin_slots);
        CHECK(b.adapter_pin_slots_used[BLASIUS_WIDTH_ILP64] == 1);
    }
}

TEST_CASE("Build info reads consistently while other threads look up Adapter routes", "[adapter_route][race][pin][build_info]") {
    REQUIRE_PIN_SLOTS();
    if (detail::adapterPinSlots() < 2) { SKIP("needs 2 pinned slots per width"); }
    const int slots = detail::adapterPinSlots();
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());

    std::atomic<bool> stop{false};
    std::atomic<int> bad{0};
    std::atomic<int> reads{0};
    // Readers: each width's count only rises, and never past the slots.
    std::vector<std::thread> threads;
    threads.reserve(2);
    for (int r = 0; r < 2; ++r) {
        threads.emplace_back([&] {
            std::array<int, 2> last{0, 0};
            while (!stop.load(std::memory_order_relaxed)) {
                blasius_build_info b{};
                if (blasius_get_build_info(&b) != BLASIUS_STATUS_OK) { bad.fetch_add(1); }
                for (std::size_t w = 0; w < 2; ++w) {
                    const int used = b.adapter_pin_slots_used[w];
                    if (used < last[w] || used > slots) { bad.fetch_add(1); }
                    last[w] = used;
                }
                reads.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    // Lookups: two identities per width, from four threads, many times.
    std::vector<std::thread> lookups;
    lookups.reserve(4);
    for (int i = 0; i < 4; ++i) {
        lookups.emplace_back([&table, &bad, i] {
            const auto width = i % 2 == 0 ? LP64 : ILP64;
            const auto* lib = i < 2 ? FORTRAN_PROVIDER_A : FORTRAN_PROVIDER_B;
            for (int n = 0; n < 50; ++n) {
                if (table.lookupNamed(fortranFx(lib, width), "LAPACKE_dgesv").status != Status::Ok) { bad.fetch_add(1); }
            }
        });
    }
    for (auto& t : lookups) {
        t.join();
    }
    stop = true;
    for (auto& t : threads) {
        t.join();
    }

    INFO("build info reads: " << reads.load());
    CHECK(bad.load() == 0);
    CHECK(reads.load() > 0);
    CHECK(buildInfoUsed(LP64) == 2);
    CHECK(buildInfoUsed(ILP64) == 2);
}

TEST_CASE("With no pinned slots a lookup of an Adapter route is refused with one Warning", "[adapter_route][lookup][pin0]") {
    // A BLASIUS_ADAPTER_PIN_SLOTS=0 build has no slots; any other is capped to none.
    detail::setAdapterPinLimit(0);
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    LogCapture log;
    for (int i = 0; i < 3; ++i) {
        const auto l = table.lookup("LAPACKE_dgesv", LP64);
        CHECK(l.status == Status::Unsupported);
        CHECK_FALSE(l.found());
        CHECK(l.detail.find("LAPACKE Adapter") != std::string::npos);
    }
    CHECK(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_B, ILP64), "LAPACKE_dgesv").status == Status::Unsupported);
    const auto text = log.text();
    INFO(text);
    CHECK(count(text, "[warning]") - count(text, "serves no CBLAS") == 1); // the fixture has no BLAS: see above
    CHECK(text.find("0 pinned Adapter entry slots") != std::string::npos);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 0);
    double b0 = 0;
    REQUIRE(dgesv(LP64, b0) == 0); // the stubs still route through the Adapter
    CHECK(b0 == 10.0);
}

TEST_CASE("Lookups of native and Gap routes are unchanged and use no pinned slot", "[adapter_route][lookup][pin]") {
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&gapBaseline);
    // Native: the provider's own symbol.
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_NATIVE, LP64)).has_value());
    const auto native = table.lookup("LAPACKE_dgesv", LP64);
    REQUIRE(native.status == Status::Ok);
    CHECK(native.fn == table.lookupRaw("fxf_LAPACKE_dgesv", LP64).fn);
    // A Gap: the Baseline provider's own symbol.
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64, cfg::LapackeSource::Native)).has_value());
    const auto gap = table.lookup("LAPACKE_dgesv", LP64);
    REQUIRE(gap.status == Status::Ok);
    void* handle = dlopen(GAP_BASELINE_LIB, RTLD_NOW | RTLD_NOLOAD);
    REQUIRE(handle != nullptr);
    CHECK(gap.fn == dlsym(handle, "fxb_LAPACKE_dgesv"));
    dlclose(handle);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 0);
    // The NaN-check pair is BLASius's own, at both widths, and needs no provider.
    CHECK(table.lookup("LAPACKE_set_nancheck", LP64).fn == reinterpret_cast<void*>(&LAPACKE_set_nancheck));
    CHECK(table.lookup("LAPACKE_get_nancheck", ILP64).fn == reinterpret_cast<void*>(&LAPACKE_get_nancheck_64));
}

TEST_CASE("A private table's pinned slots are freed with it", "[adapter_route][lookup][pin]") {
    REQUIRE_PIN_SLOTS();
    {
        DispatchTable table;
        REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
        const auto a = table.lookup("LAPACKE_dgesv", LP64);
        REQUIRE(a.status == Status::Ok);
        CHECK(dgesvThrough(a.fn, LP64) == 10.0);
        CHECK(detail::adapterPinSlotsUsed(LP64) == 1);
    }
    CHECK(detail::adapterPinSlotsUsed(LP64) == 0);
}

// ------------------------------------------------------------ a provider that serves no LAPACKE

TEST_CASE("A provider that serves no LAPACKE never fails its Swap, on_missing=abort included", "[adapter_route][on_missing]") {
    {
        DispatchTable table;
        table.setBaselineSource(&gapBaseline);
        LogCapture log;
        REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64, cfg::LapackeSource::Native)).has_value());
        // The LAPACKE Warning, and the CBLAS one: the fixture has Fortran LAPACK only.
        CHECK(count(log.text(), "[warning]") == 2);
        CHECK(count(log.text(), "serves no CBLAS") == 1);
        CHECK(log.text().find("serves no LAPACKE (lapacke=native: no fxf_LAPACKE_dgetrf)") != std::string::npos);
        CHECK(log.text().find("every LAPACKE routine is a Gap on the dense lp64 Slot, served by the baseline provider '" GAP_BASELINE_LIB
                              "'") != std::string::npos);
    }
    {
        DispatchTable table;
        // Same as CBLAS (ADR 0008: no fail-at-load mode): the Swap succeeds with one Warning,
        // and a Gap aborts at its call.
        table.setOnMissing(OnMissing::Abort);
        table.setBaselineSource(&gapBaseline);
        LogCapture log;
        REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64, cfg::LapackeSource::Native)).has_value());
        CHECK(table.hasProvider(LP64));
        CHECK(count(log.text(), "serves no LAPACKE") == 1);
        CHECK(log.text().find("dense lp64 Slot") != std::string::npos);
        CHECK(log.text().find("baseline provider '" GAP_BASELINE_LIB "'") != std::string::npos);
        CHECK(table.coverage(Surface::Lapacke, LP64).native_count == 0);
        // Under `auto` its Fortran dgetrf is enough.
        CHECK(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    }
}

// ------------------------------------------------------------ Gaps through the Adapter over the baseline

namespace {

/** @brief A Fortran-only baseline fixture (B, tag 2), `lapacke` as given. */
std::vector<cfg::ProviderConfig> fortranBaseline(cfg::IndexWidth width, cfg::LapackeSource source) {
    return {fortranFx(FORTRAN_PROVIDER_B, width, source)};
}
std::vector<cfg::ProviderConfig> baselineAuto(cfg::IndexWidth width) { return fortranBaseline(width, cfg::LapackeSource::Auto); }
std::vector<cfg::ProviderConfig> baselineAdapter(cfg::IndexWidth width) { return fortranBaseline(width, cfg::LapackeSource::Adapter); }
std::vector<cfg::ProviderConfig> baselineNative(cfg::IndexWidth width) { return fortranBaseline(width, cfg::LapackeSource::Native); }

/** @brief The baseline of the race case: native-fixture library (tag 3) used through its Fortran LAPACK only. */
std::vector<cfg::ProviderConfig> baselineOther(cfg::IndexWidth width) {
    return {fortranFx(FORTRAN_PROVIDER_NATIVE, width, cfg::LapackeSource::Adapter)};
}

/** @brief a[0] of a 2x2 LAPACKE_dgetrf through the LP64 stub: the tag of the provider that ran it. */
double dgetrfTag() {
    double a[4] = {0.0, 0.0, 0.0, 1.0};
    int ipiv[2] = {};
    const int info = LAPACKE_dgetrf(kColMajor, 2, 2, a, 2, ipiv);
    return info == 0 ? a[0] : -1000.0 - info;
}

/** @brief A Fortran-only baseline fixture A (tag 1) under `auto`. */
std::vector<cfg::ProviderConfig> baselineA(cfg::IndexWidth width) { return {fortranFx(FORTRAN_PROVIDER_A, width)}; }

/** @brief An Active provider that serves no LAPACKE: every LAPACKE routine is a Gap. */
cfg::ProviderConfig noLapacke(cfg::IndexWidth width, const char* lib = FORTRAN_PROVIDER_A) {
    return fortranFx(lib, width, cfg::LapackeSource::Native);
}

} // namespace

TEST_CASE("A Gap runs on a Fortran-only baseline through the Adapter, under lapacke=adapter and auto",
          "[adapter_route][baseline_adapter]") {
    REQUIRE_PIN_SLOTS();
    auto& table = DispatchTable::instance();
    /** One case: the baseline's `lapacke`, the Active provider's library, the baseline's library and its tag. */
    struct Case {
        std::vector<cfg::ProviderConfig> (*baseline)(cfg::IndexWidth);
        const char* active;
        const char* baseline_lib;
        double tag;
    };
    // Another Active provider per case: a table, once filled, keeps its entries.
    for (const auto& c : {
             Case{.baseline = &baselineAdapter, .active = FORTRAN_PROVIDER_A, .baseline_lib = FORTRAN_PROVIDER_B, .tag = 2.0},
             Case{.baseline = &baselineA,       .active = FORTRAN_PROVIDER_B, .baseline_lib = FORTRAN_PROVIDER_A, .tag = 1.0},
    }) {
        table.setBaselineSource(c.baseline);
        for (const auto width : {LP64, ILP64}) {
            INFO((width == ILP64 ? "ILP64" : "LP64"));
            LogCapture log;
            REQUIRE(table.swap(noLapacke(width, c.active)).has_value());
            const auto route = table.routeOf("LAPACKE_dgesv", width);
            REQUIRE(route.has_value());
            CHECK(blasius::test::required(route).route == Route::BaselineAdapter);
            CHECK(blasius::test::required(route).provider == c.baseline_lib);

            double b0 = 0;
            REQUIRE(dgesv(width, b0) == 0);
            CHECK(b0 == 10.0 * c.tag); // the baseline's Fortran dgesv ran, through the Adapter
            // The first-use Gap Warning names the Adapter and the baseline.
            const auto text = log.text();
            INFO(text);
            CHECK(count(text, "through the LAPACKE Adapter") == 1);
            CHECK(text.find(c.baseline_lib) != std::string::npos);
            CHECK(dgesv(width, b0) == 0); // later calls log nothing more
            CHECK(count(log.text(), "through the LAPACKE Adapter") == 1);

            const auto report = table.coverage(Surface::Lapacke, width);
            CHECK(report.baseline_provider == c.baseline_lib);
            CHECK(report.adapter_count == 0);
            std::size_t via_baseline = 0;
            for (const auto& g : report.gaps) {
                via_baseline += g.route == Route::BaselineAdapter ? 1 : 0;
            }
            CHECK(via_baseline == adapterBuiltRoutines());
        }
    }
}

TEST_CASE("lapacke=native on a Fortran-only baseline leaves the Gap Unserved, with a Warning at open",
          "[adapter_route][baseline_adapter]") {
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&baselineNative);
    LogCapture log;
    REQUIRE(table.swap(noLapacke(LP64)).has_value());
    double b0 = 0;
    CHECK(dgesv(LP64, b0) == BLASIUS_LAPACK_INFO_UNSERVED);
    CHECK(b0 == 1.0); // nothing ran
    CHECK(blasius::test::required(table.routeOf("LAPACKE_dgesv", LP64)).route == Route::Unserved);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 0);

    const auto text = log.text();
    INFO(text);
    CHECK(count(text, "baseline provider '" FORTRAN_PROVIDER_B "' (lp64) serves no LAPACKE") == 1);
    CHECK(text.find("(lapacke=native: no fxf_LAPACKE_dgetrf)") != std::string::npos);
}

TEST_CASE("A full pool leaves a baseline's Adapter Gap Unserved, with one Warning naming the baseline",
          "[adapter_route][baseline_adapter][pin]") {
    REQUIRE_PIN_SLOTS();
    detail::setAdapterPinLimit(0); // the test hook for a K=0 build
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&baselineAuto);
    LogCapture log;
    REQUIRE(table.swap(noLapacke(LP64)).has_value());
    double b0 = 0;
    CHECK(dgesv(LP64, b0) == BLASIUS_LAPACK_INFO_UNSERVED);
    CHECK(dgesv(LP64, b0) == BLASIUS_LAPACK_INFO_UNSERVED);
    CHECK(dgetrfTag() == -1000.0 - static_cast<double>(BLASIUS_LAPACK_INFO_UNSERVED));

    const auto text = log.text();
    INFO(text);
    CHECK(count(text, "pinned Adapter entry slots") == 1);
    CHECK(text.find("the baseline provider '" FORTRAN_PROVIDER_B "'") != std::string::npos); // names the Baseline provider
    CHECK(text.find("BLASIUS_ADAPTER_PIN_SLOTS") != std::string::npos);
}

TEST_CASE("Changing baseline= after resolution leaves old entries on the old baseline while other threads call",
          "[adapter_route][baseline_adapter][race]") {
    REQUIRE_PIN_SLOTS();
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&baselineAuto);
    REQUIRE(table.swap(noLapacke(LP64)).has_value());
    double b0 = 0;
    REQUIRE(dgesv(LP64, b0) == 0);
    REQUIRE(b0 == 20.0); // dgesv's entry is now on baseline B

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
                double r = 0;
                if (dgesv(LP64, r) != 0 || r != 20.0) { wrong.fetch_add(1, std::memory_order_relaxed); }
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
    CHECK(dgetrfTag() == 3.0);
    const int seen = calls.load(std::memory_order_relaxed);
    const bool called_after = all_started && waitFor([&] { return calls.load(std::memory_order_relaxed) != seen; });
    stop = true;
    for (auto& t : callers) {
        t.join();
    }
    INFO("calls: " << calls.load() << ", callers started: " << started.load());
    CHECK(all_started);       // every caller was calling before the first change
    CHECK(called_after);      // and a call finished after the last
    CHECK(wrong.load() == 0); // dgesv kept running on the old baseline, whatever baseline= became
    CHECK(dgesv(LP64, b0) == 0);
    CHECK(b0 == 20.0);
}

// ------------------------------------------------------------ nancheck

TEST_CASE("LAPACKE_set_nancheck(0) turns NaN checks off for the Adapter, as an Application override", "[adapter_route][nancheck]") {
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, ILP64)).has_value());
    const double nan = std::numeric_limits<double>::quiet_NaN();
    double b0 = 0;

    LAPACKE_set_nancheck(1);
    CHECK(LAPACKE_get_nancheck() == 1);
    CHECK(dgesv(LP64, b0, nan) == -4); // netlib's NaN check on A, before any Fortran call
    CHECK(b0 == 1.0);

    LAPACKE_set_nancheck(0);
    CHECK(LAPACKE_get_nancheck() == 0);
    CHECK(LAPACKE_get_nancheck_64() == 0);
    CHECK(dgesv(LP64, b0, nan) == 0); // no check: the Fortran routine ran
    CHECK(b0 == 10.0);
    CHECK(dgesv(ILP64, b0, nan) == 0);

    // Recorded as an Application override, by this executable.
    auto& resolver = cfg::process_resolver();
    const auto pc = resolver.process_view();
    REQUIRE(pc.nancheck.value.has_value());
    CHECK(blasius::test::required(pc.nancheck.value) == cfg::nancheck::off);
    CHECK(pc.nancheck.prov.src == cfg::source::application);
    CHECK_FALSE(pc.nancheck.prov.caller.empty());
    CHECK(pc.nancheck.prov.caller.object.find("blasius_lapacke_route_tests") != std::string::npos);
    const auto explained = resolver.explain();
    CHECK(explained.find("nancheck = off") != std::string::npos);
}

TEST_CASE("A set nancheck reaches each provider's own LAPACKE at Swap prepare and on set", "[adapter_route][nancheck]") {
    auto& table = DispatchTable::instance();
    LAPACKE_set_nancheck(0); // before the provider is prepared
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_NATIVE, LP64)).has_value());
    using get_t = int();
    auto* provider_get = table.lookupRaw("fxf_LAPACKE_get_nancheck", LP64).as<get_t>();
    REQUIRE(provider_get != nullptr);
    CHECK(provider_get() == 0); // applied at prepare

    LAPACKE_set_nancheck(1);
    CHECK(provider_get() == 1); // applied to the Active provider at once
    CHECK(LAPACKE_get_nancheck() == 1);
}

TEST_CASE("A set nancheck reaches the Gap baseline before its first use", "[adapter_route][nancheck]") {
    auto& table = DispatchTable::instance();
    table.setBaselineSource(&nativeFxBaseline);
    LAPACKE_set_nancheck(0);
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64, cfg::LapackeSource::Native)).has_value());
    double b0 = 0;
    CHECK(dgesv(LP64, b0) == 77); // a Gap: the baseline's native LAPACKE_dgesv
    CHECK(blasius::test::required(table.routeOf("LAPACKE_dgesv", LP64)).provider == FORTRAN_PROVIDER_NATIVE);

    // The baseline library's own flag, read from the mapping BLASius opened.
    void* handle = dlopen(FORTRAN_PROVIDER_NATIVE, RTLD_NOW | RTLD_NOLOAD);
    REQUIRE(handle != nullptr);
    auto* provider_get = reinterpret_cast<int (*)()>(dlsym(handle, "fxf_LAPACKE_get_nancheck"));
    REQUIRE(provider_get != nullptr);
    CHECK(provider_get() == 0);
    LAPACKE_set_nancheck(1); // and an open baseline follows a later set
    CHECK(provider_get() == 1);
    dlclose(handle);
}

TEST_CASE("Unset, nancheck leaves providers alone; set from the environment it applies at first use", "[adapter_route][nancheck]") {
    {
        FakeProcess p;
        cfg::resolver r{p.options()};
        DispatchTable dense{r};
        REQUIRE(dense.swap(fortranFx(FORTRAN_PROVIDER_NATIVE, LP64)).has_value());
        CHECK_FALSE(dense.nancheck().has_value());
        CHECK(dense.lookupRaw("fxf_LAPACKE_get_nancheck", LP64).as<int()>()() == -1); // never touched
    }
    {
        FakeProcess p;
        p.env["BLASIUS_NANCHECK"] = "off";
        cfg::resolver r{p.options()};
        DispatchTable dense{r};
        sparse::SparseSlots sparse{r};
        Configuration conf{r, dense, sparse};
        REQUIRE(dense.swap(fortranFx(FORTRAN_PROVIDER_NATIVE, LP64)).has_value());
        REQUIRE(dense.nancheck() == std::optional<bool>{false});
        CHECK(dense.lookupRaw("fxf_LAPACKE_get_nancheck", LP64).as<int()>()() == 0);
        CHECK_FALSE(detail::adapterNancheck());
        CHECK_FALSE(conf.nancheckEffective());
        CHECK(r.process_view().nancheck.prov.src == cfg::source::env);
    }
}

// ------------------------------------------------------------ the Accelerate preset

TEST_CASE("The Accelerate preset is lapacke=auto and lands on the Adapter with no flag", "[adapter_route][presets]") {
    cfg::resolver_options opts;
    opts.getenv_fn = [](const char*) -> const char* { return nullptr; };
    opts.read_file = [](const std::string&, std::string&) { return false; };
    opts.library_dir = [] { return std::string{}; };
    opts.platform = presets::Platform::MacosArm64;
    const cfg::resolver r{opts};

    auto& table = DispatchTable::instance();
    for (const auto width : {LP64, ILP64}) {
        const auto w = width == ILP64 ? cfg::width::ilp64 : cfg::width::lp64;
        provider_spec spec;
        spec.name = "accelerate";
        const auto previewed = r.preview(cfg::field::provider, cfg::make_slot(cfg::surface::dense, w), w, spec);
        REQUIRE(previewed.has_value());
        const cfg::provider_choice& choice = *previewed;
        CHECK(choice.effective.lapacke == lapacke::auto_);
        CHECK(choice.stated.lapacke == lapacke::unset); // no flag
        CHECK(choice.effective.cblas == cblas::native); // Accelerate has CBLAS: the preset states native

        const auto candidates = providers::candidatesFor(choice, width, presets::Platform::MacosArm64);
        REQUIRE_FALSE(candidates.empty());
        auto c = candidates.front();
        CHECK(c.lapacke == cfg::LapackeSource::Auto);
        CHECK(c.cblas == cfg::CblasSource::Native);
        CHECK(cfg::fortranMangling(c) == cfg::FortranMangling::accelerate(width == ILP64));
        // $NEWLAPACK returns REAL as float and COMPLEX through a hidden first pointer.
        CHECK(choice.effective.fortran_returns == fortran_returns::intel);
        CHECK(c.fortran_returns == cfg::FortranReturns::Intel);

        // The Accelerate-mangled Fortran-only fixture stands in for the framework.
        c.lib_path = FORTRAN_PROVIDER_ACCELERATE;
        REQUIRE(table.swap(c).has_value());
        CHECK(blasius::test::required(table.routeOf("LAPACKE_dgesv", width)).route == Route::Adapter);
        double b0 = 0;
        CHECK(dgesv(width, b0) == 0);
        CHECK(b0 == 40.0);
    }
}
