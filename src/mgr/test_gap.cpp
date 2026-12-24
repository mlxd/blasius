// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_gap.cpp
 * @brief Gap fallback to the Baseline provider (ADR 0008): per-routine
 *        fallback decided at table-fill time, lazy open, log-once,
 *        `on_missing`, Unserved routines (their status and stubs), coverage report
 *        and per-routine query.
 *
 * Two fixture libraries stand in for the providers: the "active" one
 * lacks cblas_drotmg, cblas_dscal and LAPACKE_dgesv, the "baseline" one lacks
 * cblas_dasum, and cblas_dnrm2 is in neither (see test_gap_provider.c).
 *
 * Tests that go through the weak stubs use the process-wide table, whose
 * filled entries are retained for the life of the process, so each such
 * case needs its own process: ctest runs every case separately.
 * Everything else uses a private DispatchTable.
 *
 * Death tests fork a child that aborts on purpose; the child switches
 * core dumps off first (tests/blasius_test_nocore.h).
 */
// NOLINTBEGIN(bugprone-unchecked-optional-access): test assertions dereference the optional under test; the check does not model Catch2's REQUIRE
// NOLINTBEGIN(concurrency-mt-unsafe): the test sets and reads the process environment on the Catch2 thread, before the code under test reads it
#include <algorithm>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "blasius/blasius.h"
#include "blasius_test_nocore.h"
#include "cxx/gap_unserved_decode.hpp"
#include "dispatch_table.hpp"

#if defined(__unix__) || defined(__APPLE__)
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace blasius;
namespace cfg = blasius::config;

#ifndef GAP_ACTIVE_LIB
#error "GAP_ACTIVE_LIB / GAP_BASELINE_LIB must name the gap fixture libraries"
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

cfg::ProviderConfig fixture(const char* lib, const char* prefix, cfg::IndexWidth width) {
    return {.lib_path = lib, .prefix = prefix, .suffix = width == ILP64 ? "64_" : "", .index_width = width};
}
cfg::ProviderConfig activeFx(cfg::IndexWidth width = LP64) { return fixture(GAP_ACTIVE_LIB, "fxa_", width); }
cfg::ProviderConfig baselineFx(cfg::IndexWidth width = LP64) { return fixture(GAP_BASELINE_LIB, "fxb_", width); }

std::vector<cfg::ProviderConfig> fakeBaseline(cfg::IndexWidth width) { return {baselineFx(width)}; }
/** @brief A baseline source whose only candidate is the active fixture itself. */
std::vector<cfg::ProviderConfig> activeIsBaseline(cfg::IndexWidth width) { return {activeFx(width)}; }
std::vector<cfg::ProviderConfig> noBaseline(cfg::IndexWidth /*unused*/) { return {}; }

const double kOnes[3] = {1.0, 1.0, 1.0};

/**
 * @brief Redirects fd 2 to a temporary file for the life of the object, so a test can read what
 *        BLASius logged.
 */
class StderrCapture {
  public:
    StderrCapture() : file_(std::tmpfile()), saved_(dup(2)) {
        std::fflush(stderr);
        // NOLINTNEXTLINE(clang-analyzer-core.NonNullParamChecker): tmpfile fails only with no usable temporary directory
        dup2(fileno(file_), 2);
    }
    ~StderrCapture() {
        restore();
        std::fclose(file_);
    }
    StderrCapture(const StderrCapture&) = delete;
    StderrCapture(StderrCapture&&) = delete;
    StderrCapture& operator=(const StderrCapture&) = delete;
    StderrCapture& operator=(StderrCapture&&) = delete;

    std::string text() {
        std::fflush(stderr);
        std::string out;
        std::rewind(file_); // NOLINT(bugprone-unsafe-functions): rewind also clears the EOF and error indicators
        char buf[512];
        // NOLINTNEXTLINE(clang-analyzer-unix.Stream,clang-analyzer-unix.Errno): rewind above resets the position and indicators; a short read ends the loop
        while (auto n = std::fread(buf, 1, sizeof buf, file_)) {
            out.append(buf, n);
        }
        std::fseek(file_, 0, SEEK_END);
        return out;
    }

  private:
    void restore() {
        if (saved_ >= 0) {
            dup2(saved_, 2);
            close(saved_);
            saved_ = -1;
        }
    }
    std::FILE* file_;
    int saved_;
};

std::size_t count(const std::string& haystack, const std::string& needle) {
    std::size_t n = 0;
    for (auto pos = haystack.find(needle); pos != std::string::npos; pos = haystack.find(needle, pos + needle.size())) {
        ++n;
    }
    return n;
}

#if defined(__unix__) || defined(__APPLE__)
struct DeathResult {
    bool aborted{false};
    std::string output; /**< the child's stderr */
};

/**
 * @brief Runs `body` in a forked child that is expected to abort.
 *
 * The child has core dumps off and its stderr piped back.
 */
DeathResult runAborting(const std::function<void()>& body) {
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
        body();
        _exit(0); // survived: the parent sees a normal exit
    }
    close(fds[1]);
    DeathResult result;
    char buf[512];
    while (auto n = read(fds[0], buf, sizeof buf)) {
        if (n < 0) { break; }
        result.output.append(buf, static_cast<std::size_t>(n));
    }
    close(fds[0]);
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    result.aborted = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
    return result;
}
#endif

} // namespace

TEST_CASE("A Gap is served by the Baseline provider through the stubs", "[gap][stubs]") {
    auto& table = DispatchTable::instance();
    table.reset();
    table.setBaselineSource(&fakeBaseline);
    table.setOnMissing(OnMissing::Baseline);
    REQUIRE(table.swap(activeFx()).has_value());

    const auto lookups_before = detail::symbolLookupCount();
    StderrCapture capture;

    REQUIRE(blasius_cblas_ddot(3, kOnes, 1, kOnes, 1) == 3.0); // native: the active fixture
    double d1 = 1;
    double d2 = 1;
    double b1 = 1;
    double p[5] = {-1, 0, 0, 0, 0};
    blasius_cblas_drotmg(&d1, &d2, &b1, 1.0, p);
    REQUIRE(p[0] == 1.0); // the baseline fixture ran (it stores its thread count)

    double a = 1;
    double b = 1;
    int ipiv = 0;
    REQUIRE(blasius_LAPACKE_dgesv(101, 1, 1, &a, 1, &ipiv, &b, 1) == 200); // 200 is the baseline fixture

    // Repeat calls take the filled entry: no second log, no further lookup.
    const auto lookups_after_first = detail::symbolLookupCount();
    for (int i = 0; i < 5; ++i) {
        blasius_cblas_drotmg(&d1, &d2, &b1, 1.0, p);
        REQUIRE(blasius_LAPACKE_dgesv(101, 1, 1, &a, 1, &ipiv, &b, 1) == 200);
    }
    REQUIRE(detail::symbolLookupCount() == lookups_after_first);
    REQUIRE(lookups_after_first > lookups_before);

    const auto log = capture.text();
    REQUIRE(count(log, "cblas_drotmg") == 1);
    REQUIRE(count(log, "LAPACKE_dgesv") == 1);
    REQUIRE(count(log, "[warning]") == 2);
    REQUIRE(log.find(GAP_ACTIVE_LIB) != std::string::npos);
    REQUIRE(log.find(GAP_BASELINE_LIB) != std::string::npos);
    table.reset();
}

TEST_CASE("The Baseline provider is not opened until the first Gap hit", "[gap][lazy]") {
    DispatchTable table;
    table.setBaselineSource(&fakeBaseline);

    const auto opens_before = detail::libraryOpenCount();
    REQUIRE(table.swap(activeFx()).has_value());
    REQUIRE(detail::libraryOpenCount() == opens_before + 1); // the active provider only

    using ddot_t = double(const int, const double*, const int, const double*, const int);
    REQUIRE(table.lookup("cblas_ddot", LP64).as<ddot_t>()(3, kOnes, 1, kOnes, 1) == 3.0);
    REQUIRE(table.lookup("cblas_dasum", LP64).fn != nullptr);
    REQUIRE(detail::libraryOpenCount() == opens_before + 1); // native hits never open it

    REQUIRE(table.lookup("cblas_drotmg", LP64).fn != nullptr);
    REQUIRE(detail::libraryOpenCount() == opens_before + 2); // first Gap hit
    REQUIRE(table.lookup("LAPACKE_dgesv", LP64).fn != nullptr);
    REQUIRE(detail::libraryOpenCount() == opens_before + 2); // opened once
}

TEST_CASE("Concurrent first Gap hits open the baseline once and log once", "[gap][race]") {
    DispatchTable table;
    table.setBaselineSource(&fakeBaseline);
    REQUIRE(table.swap(activeFx()).has_value());
    const auto opens = detail::libraryOpenCount();
    StderrCapture capture;

    constexpr int kThreads = 8;
    std::atomic<bool> go{false};
    std::vector<void*> got(kThreads, nullptr);
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int i = 0; i < kThreads; ++i) {
        threads.emplace_back([&, i] {
            while (!go.load()) {}
            got[static_cast<std::size_t>(i)] = table.lookup("cblas_drotmg", LP64).fn;
        });
    }
    go = true;
    for (auto& t : threads) {
        t.join();
    }
    REQUIRE(got[0] != nullptr);
    REQUIRE(std::ranges::all_of(got, [&](void* p) { return p == got[0]; }));
    REQUIRE(detail::libraryOpenCount() == opens + 1);
    REQUIRE(count(capture.text(), "cblas_drotmg") == 1);
}

TEST_CASE("Gap fallback never crosses width", "[gap][width]") {
    DispatchTable table;
    table.setBaselineSource(&fakeBaseline);
    REQUIRE(table.swap(activeFx(LP64)).has_value());
    REQUIRE(table.swap(activeFx(ILP64)).has_value());

    // Each width's Gap goes to the baseline of that width: its symbols are
    // distinct, so a crossed fallback would hand back the wrong pointer.
    using rotmg_t = void(double*, double*, double*, const double, double*);
    auto* lp = table.lookup("cblas_drotmg", LP64).as<rotmg_t>();
    auto* ilp = table.lookup("cblas_drotmg", ILP64).as<rotmg_t>();
    REQUIRE(lp != nullptr);
    REQUIRE(ilp != nullptr);
    REQUIRE(lp != ilp);
    REQUIRE(table.routeOf("cblas_drotmg", ILP64)->provider == GAP_BASELINE_LIB);
}

TEST_CASE("Named lookup serves a Gap from the Baseline provider without publishing", "[gap][lookup]") {
    DispatchTable table;
    table.setBaselineSource(&fakeBaseline);
    using ddot_t = double(const int, const double*, const int, const double*, const int);

    const auto native = table.lookupNamed(activeFx(), "cblas_ddot");
    REQUIRE(native.status == Status::Ok);
    REQUIRE(native.as<ddot_t>()(3, kOnes, 1, kOnes, 1) == 3.0);

    // drotmg is a Gap of the active fixture: the pointer is the baseline's.
    const auto gap = table.lookupNamed(activeFx(), "cblas_drotmg");
    REQUIRE(gap.status == Status::Ok);
    REQUIRE(gap.found());
    const auto baseline = table.lookupNamed(baselineFx(), "cblas_drotmg");
    REQUIRE(baseline.fn == gap.fn);

    // Nothing was published, and the Gap is as pinned as a native pointer.
    REQUIRE_FALSE(table.hasProvider(LP64));
    REQUIRE(table.slotInfo(LP64).swap_count == 0);
    REQUIRE(table.lookupNamed(activeFx(), "cblas_drotmg").fn == gap.fn);

    // A routine neither provider serves is Unserved, with no pointer, and nothing aborts.
    const auto neither = table.lookupNamed(activeFx(), "cblas_dnrm2");
    REQUIRE(neither.status == Status::Unserved);
    REQUIRE_FALSE(neither.found());
    const auto no_info = table.lookupNamed(activeFx(), "LAPACKE_dgesvxx");
    REQUIRE(no_info.status == Status::Unserved);
    REQUIRE_FALSE(no_info.found());

    // Under on_missing=abort a named lookup finds no fallback either.
    table.setOnMissing(OnMissing::Abort);
    REQUIRE(table.lookupNamed(activeFx(), "LAPACKE_dgesv").status == Status::SymbolNotFound);
    REQUIRE(table.lookupNamed(activeFx(), "cblas_ddot").found());
}

namespace {

/**
 * @brief Every argument of one LAPACKE_dgesvxx call, filled with a byte pattern, so a test can see
 *        that an Unserved call left each one bitwise untouched.
 */
template <class Int>
struct DgesvxxArgs {
    static constexpr int kN = 3;
    double a[kN * kN]{}, af[kN * kN]{}, r[kN]{}, c[kN]{}, b[kN]{}, x[kN]{};
    double rcond{}, rpvgrw{}, berr{}, err_norm[3]{}, err_comp[3]{}, params[3]{};
    Int ipiv[kN]{};
    char equed{};

    DgesvxxArgs() { std::memset(static_cast<void*>(this), 0xA5, sizeof *this); }

    Int call() {
        if constexpr (sizeof(Int) == 8) {
            return blasius_LAPACKE_dgesvxx_64(102, 'E', 'N', kN, 1, a, kN, af, kN, ipiv, &equed, r, c, b, kN, x, kN, &rcond, &rpvgrw, &berr,
                                              1, err_norm, err_comp, 3, params);
        } else {
            return blasius_LAPACKE_dgesvxx(102, 'E', 'N', kN, 1, a, kN, af, kN, ipiv, &equed, r, c, b, kN, x, kN, &rcond, &rpvgrw, &berr, 1,
                                           err_norm, err_comp, 3, params);
        }
    }
};

/**
 * @brief Three calls at one width of a routine both fixtures lack: each returns the reserved
 *        `info`, and every buffer is bitwise unchanged.
 */
template <class Int>
void requireUnservedCalls() {
    DgesvxxArgs<Int> args;
    DgesvxxArgs<Int> before;
    for (int i = 0; i < 3; ++i) {
        const Int info = args.call();
        REQUIRE(info == Int{BLASIUS_LAPACK_INFO_UNSERVED});
        REQUIRE(blasius_lapack_info_status(info) == BLASIUS_STATUS_UNSERVED);
        // Both decoders classify it as Unserved: the C kind, and the C++
        // wrapper's error branch, which keeps the width's own integer type.
        REQUIRE(blasius_lapack_info_classify(info) == BLASIUS_LAPACK_INFO_KIND_UNSERVED);
        requireWrapperDecodesUnserved(info);
        // NOLINTNEXTLINE(bugprone-suspicious-memory-comparison): both objects are memset whole, padding included, so every byte compared is a known pattern
        REQUIRE(std::memcmp(&args, &before, sizeof args) == 0);
    }
}

} // namespace

TEST_CASE("An Unserved LAPACKE call returns the reserved info and touches no argument", "[gap][unserved]") {
    auto& table = DispatchTable::instance();
    table.reset();
    table.setBaselineSource(&fakeBaseline);
    table.setOnMissing(OnMissing::Baseline);
    REQUIRE(table.swap(activeFx()).has_value());
    REQUIRE(table.swap(activeFx(ILP64)).has_value());

    StderrCapture capture;
    requireUnservedCalls<blasius_int>();
    // ILP64: the same value, sign-extended into the 64-bit return.
    requireUnservedCalls<blasius_int64>();
    const blasius_int64 wide = DgesvxxArgs<blasius_int64>{}.call();
    REQUIRE(static_cast<std::uint64_t>(wide) >> 32U == 0xFFFFFFFFU);
    REQUIRE(wide == std::int64_t{BLASIUS_LAPACK_INFO_UNSERVED});

    // One Error per width, naming both providers; later calls log nothing.
    const auto log = capture.text();
    REQUIRE(count(log, "[error]") == 2);
    REQUIRE(count(log, "LAPACKE_dgesvxx") == 2);
    REQUIRE(count(log, "(lp64)") == 1);
    REQUIRE(count(log, "(ilp64)") == 1);
    REQUIRE(count(log, GAP_ACTIVE_LIB) == 2);
    REQUIRE(count(log, GAP_BASELINE_LIB) == 2);

    // The entry holds the stub now, yet a lookup still has no pointer to give.
    const auto looked = table.lookup("LAPACKE_dgesvxx", LP64);
    REQUIRE(looked.status == Status::Unserved);
    REQUIRE_FALSE(looked.found());
    REQUIRE(table.routeOf("LAPACKE_dgesvxx", LP64)->route == Route::Unserved);
    table.reset();
}

TEST_CASE("Concurrent first Unserved calls log once", "[gap][unserved][race]") {
    auto& table = DispatchTable::instance();
    table.reset();
    table.setBaselineSource(&fakeBaseline);
    table.setOnMissing(OnMissing::Baseline);
    REQUIRE(table.swap(activeFx()).has_value());

    StderrCapture capture;
    std::vector<std::thread> threads;
    threads.reserve(8);
    std::atomic<int> unserved{0};
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&] {
            DgesvxxArgs<blasius_int> args;
            if (args.call() == BLASIUS_LAPACK_INFO_UNSERVED) { unserved.fetch_add(1); }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    REQUIRE(unserved.load() == 8);
    REQUIRE(count(capture.text(), "LAPACKE_dgesvxx") == 1);
    table.reset();
}

TEST_CASE("Gap entries survive a Swap away and back", "[gap][swap]") {
    DispatchTable table;
    table.setBaselineSource(&fakeBaseline);
    REQUIRE(table.swap(activeFx()).has_value());
    void* const first = table.lookup("cblas_drotmg", LP64).fn;
    REQUIRE(first != nullptr);

    StderrCapture capture;
    REQUIRE(table.swap(baselineFx()).has_value()); // the baseline fixture as Active
    REQUIRE(table.swap(activeFx()).has_value());

    const auto lookups = detail::symbolLookupCount();
    const auto opens = detail::libraryOpenCount();
    REQUIRE(table.lookup("cblas_drotmg", LP64).fn == first);
    REQUIRE(detail::symbolLookupCount() == lookups);
    REQUIRE(detail::libraryOpenCount() == opens);
    REQUIRE(count(capture.text(), "[warning]") == 0); // not logged again either
}

TEST_CASE("The requested thread count reaches the baseline before its first use", "[gap][threads]") {
    DispatchTable table;
    table.setBaselineSource(&fakeBaseline);
    REQUIRE(table.setNumThreads(5).has_value());
    REQUIRE(table.swap(activeFx()).has_value());

    using rotmg_t = void(double*, double*, double*, const double, double*);
    double d1 = 1;
    double d2 = 1;
    double b1 = 1;
    double p[5] = {};
    table.lookup("cblas_drotmg", LP64).as<rotmg_t>()(&d1, &d2, &b1, 1.0, p);
    REQUIRE(p[0] == 5.0); // the fixture reports the count it held at the call

    // A later request follows the baseline too, once it is open.
    REQUIRE(table.setNumThreads(2).has_value());
    table.lookup("cblas_drotmg", LP64).as<rotmg_t>()(&d1, &d2, &b1, 1.0, p);
    REQUIRE(p[0] == 2.0);
}

TEST_CASE("Coverage report lists exactly the Gaps and where they go", "[gap][coverage]") {
    DispatchTable table;
    table.setBaselineSource(&fakeBaseline);

    SECTION("no Active provider") {
        const auto report = table.coverage(Surface::Cblas, LP64);
        REQUIRE_FALSE(report.active);
        REQUIRE(report.gaps.empty());
        REQUIRE(table.routeOf("cblas_ddot", LP64)->route == Route::Unserved);
    }

    REQUIRE(table.swap(activeFx()).has_value());
    const auto opens = detail::libraryOpenCount();

    const auto names = [](const CoverageReport& r) {
        std::vector<std::string> out;
        out.reserve(r.gaps.size());
        for (const auto& g : r.gaps) {
            out.push_back(g.routine);
        }
        std::ranges::sort(out);
        return out;
    };

    // The fixture serves two CBLAS routines and one LAPACKE routine natively;
    // every other routine of the Surface is a Gap, and the baseline fixture
    // serves cblas_drotmg, cblas_dscal and LAPACKE_dgesv.
    const auto cblas = table.coverage(Surface::Cblas, LP64);
    REQUIRE(cblas.active);
    REQUIRE(cblas.active_provider == GAP_ACTIVE_LIB);
    REQUIRE(cblas.baseline_provider == GAP_BASELINE_LIB);
    REQUIRE(cblas.native_count == 2); // cblas_ddot, cblas_dasum
    REQUIRE(cblas.native_count + cblas.gaps.size() == cblas.routine_count);

    const auto gap_names = names(cblas);
    REQUIRE(std::ranges::binary_search(gap_names, "cblas_drotmg"));
    REQUIRE_FALSE(std::ranges::binary_search(gap_names, "cblas_ddot"));
    REQUIRE_FALSE(std::ranges::binary_search(gap_names, "cblas_dasum"));
    for (const auto& g : cblas.gaps) {
        if (g.routine == "cblas_drotmg" || g.routine == "cblas_dscal") {
            REQUIRE(g.route == Route::GapBaseline);
            REQUIRE(g.provider == GAP_BASELINE_LIB);
        } else {
            REQUIRE(g.route == Route::Unserved); // missing from the baseline too
        }
    }

    // LAPACKE: the active fixture serves only dgetrf, the baseline one dgesv
    // (and dgetrf). Neither has Fortran LAPACK, so nothing goes to the Adapter.
    const auto lapacke = table.coverage(Surface::Lapacke, LP64);
    REQUIRE(lapacke.native_count == 1);
    REQUIRE(lapacke.adapter_count == 0);
    REQUIRE(lapacke.native_count + lapacke.gaps.size() == lapacke.routine_count);
    const auto served = std::ranges::count(lapacke.gaps, Route::GapBaseline, &RoutineRoute::route);
    REQUIRE(served == 1);

    // The per-routine query agrees with the report.
    for (const auto& g : cblas.gaps) {
        const auto route = table.routeOf(g.routine, LP64);
        REQUIRE(route.has_value());
        REQUIRE(route->route == g.route);
        REQUIRE(route->provider == g.provider);
    }
    REQUIRE(table.routeOf("cblas_ddot", LP64)->route == Route::Native);
    REQUIRE(table.routeOf("cblas_ddot", LP64)->provider == GAP_ACTIVE_LIB);
    REQUIRE(table.routeOf("LAPACKE_dgesv", LP64)->route == Route::GapBaseline);
    REQUIRE(table.routeOf("cblas_dnrm2", LP64)->route == Route::Unserved);
    REQUIRE_FALSE(table.routeOf("not_a_routine", LP64).has_value());

    // The report opens the baseline (it has to look in it), and only that.
    REQUIRE(detail::libraryOpenCount() == opens + 1);
}

TEST_CASE("Coverage report with no Baseline provider calls every Gap unserved", "[gap][coverage]") {
    DispatchTable table;
    table.setBaselineSource(&noBaseline);
    REQUIRE(table.swap(activeFx()).has_value());
    const auto opens = detail::libraryOpenCount();
    const auto report = table.coverage(Surface::Cblas, LP64);
    REQUIRE(report.baseline_provider.empty());
    REQUIRE(report.native_count == 2);
    REQUIRE(std::ranges::all_of(report.gaps, [](const RoutineRoute& g) { return g.route == Route::Unserved && g.provider.empty(); }));
    REQUIRE(detail::libraryOpenCount() == opens); // nothing to open
}

TEST_CASE("on_missing=abort keeps resolve() from falling back", "[gap][on_missing]") {
    DispatchTable table;
    table.setBaselineSource(&fakeBaseline);
    REQUIRE(table.swap(activeFx()).has_value());
    table.setOnMissing(OnMissing::Abort);
    REQUIRE(table.onMissing() == OnMissing::Abort);
    const auto opens = detail::libraryOpenCount();
    REQUIRE(table.lookup("cblas_drotmg", LP64).fn == nullptr);
    REQUIRE(detail::libraryOpenCount() == opens);
    REQUIRE(table.lookup("cblas_ddot", LP64).fn != nullptr);
}

TEST_CASE("on_missing=abort makes an unusable named provider a hard failure", "[gap][on_missing]") {
    DispatchTable table;
    setenv("BLASIUS_BLAS_LIB", kNoSuchLibrary, 1);
    setenv("BLASIUS_INDEX_WIDTH", "lp64", 1);

    table.setOnMissing(OnMissing::Abort);
    REQUIRE(toStatus(table.loadDefaultProvider(LP64)) == Status::NoProvider);
    REQUIRE_FALSE(table.hasProvider(LP64)); // no silent fall back to a candidate

    unsetenv("BLASIUS_BLAS_LIB");
    unsetenv("BLASIUS_INDEX_WIDTH");
}

#if defined(__unix__) || defined(__APPLE__)
TEST_CASE("on_missing=abort aborts a Gap call naming both providers", "[gap][death]") {
    const auto result = runAborting([] {
        auto& table = DispatchTable::instance();
        table.setBaselineSource(&fakeBaseline);
        table.setOnMissing(OnMissing::Abort);
        (void)table.swap(activeFx());
        double x[1] = {1.0};
        blasius_cblas_dscal(1, 2.0, x, 1);
    });
    REQUIRE(result.aborted);
    REQUIRE(result.output.find("cblas_dscal") != std::string::npos);
    REQUIRE(result.output.find(GAP_ACTIVE_LIB) != std::string::npos);
    REQUIRE(result.output.find(GAP_BASELINE_LIB) != std::string::npos);
    REQUIRE(result.output.find("on_missing=abort") != std::string::npos);
}

TEST_CASE("An Unserved CBLAS call aborts naming both providers and the configuration", "[gap][death][unserved]") {
    const auto result = runAborting([] {
        auto& table = DispatchTable::instance();
        table.setBaselineSource(&fakeBaseline);
        (void)table.swap(activeFx());
        (void)blasius_cblas_dnrm2(3, kOnes, 1); // in neither fixture
    });
    REQUIRE(result.aborted);
    REQUIRE(result.output.find("[error]") != std::string::npos);
    REQUIRE(result.output.find("cblas_dnrm2") != std::string::npos);
    REQUIRE(result.output.find(GAP_ACTIVE_LIB) != std::string::npos);
    REQUIRE(result.output.find(GAP_BASELINE_LIB) != std::string::npos);
    REQUIRE(result.output.find("baseline=") != std::string::npos);
}

TEST_CASE("An Unserved float-returning LAPACKE call aborts naming the configuration", "[gap][death][unserved]") {
    const auto result = runAborting([] {
        auto& table = DispatchTable::instance();
        table.setBaselineSource(&fakeBaseline);
        table.setOnMissing(OnMissing::Baseline);
        (void)table.swap(activeFx());
        (void)blasius_LAPACKE_dlange(102, 'F', 1, 1, kOnes, 1); // no info return, in neither fixture
    });
    REQUIRE(result.aborted);
    REQUIRE(result.output.find("LAPACKE_dlange") != std::string::npos);
    REQUIRE(result.output.find(GAP_ACTIVE_LIB) != std::string::npos);
    REQUIRE(result.output.find(GAP_BASELINE_LIB) != std::string::npos);
    REQUIRE(result.output.find("baseline=") != std::string::npos);
}

TEST_CASE("on_missing=abort aborts an Unserved LAPACKE call", "[gap][death][unserved][on_missing]") {
    const auto result = runAborting([] {
        auto& table = DispatchTable::instance();
        table.setBaselineSource(&fakeBaseline);
        table.setOnMissing(OnMissing::Abort);
        (void)table.swap(activeFx());
        DgesvxxArgs<blasius_int> args;
        (void)args.call();
    });
    REQUIRE(result.aborted);
    REQUIRE(result.output.find("LAPACKE_dgesvxx") != std::string::npos);
    REQUIRE(result.output.find("on_missing=abort") != std::string::npos);
}

TEST_CASE("on_missing=abort aborts an Unserved call when the Active provider is the baseline", "[gap][death][unserved][on_missing]") {
    const auto result = runAborting([] {
        auto& table = DispatchTable::instance();
        table.setBaselineSource(&activeIsBaseline);
        table.setOnMissing(OnMissing::Abort);
        (void)table.swap(activeFx());
        DgesvxxArgs<blasius_int> args;
        (void)args.call();
    });
    REQUIRE(result.aborted);
    REQUIRE(result.output.find("LAPACKE_dgesvxx") != std::string::npos);
    REQUIRE(result.output.find("on_missing=abort") != std::string::npos);
}

TEST_CASE("A Gap on the Active provider that is the baseline aborts", "[gap][death]") {
    const auto result = runAborting([] {
        auto& table = DispatchTable::instance();
        table.setBaselineSource(&activeIsBaseline);
        (void)table.swap(activeFx());
        double x[1] = {1.0};
        blasius_cblas_dscal(1, 2.0, x, 1);
    });
    REQUIRE(result.aborted);
    REQUIRE(result.output.find("cblas_dscal") != std::string::npos);
    // Both names are the same provider here, and both appear.
    REQUIRE(count(result.output, GAP_ACTIVE_LIB) == 2);
}

TEST_CASE("A Gap with no Baseline provider to open aborts", "[gap][death]") {
    const auto result = runAborting([] {
        auto& table = DispatchTable::instance();
        table.setBaselineSource(&noBaseline);
        (void)table.swap(activeFx());
        double x[1] = {1.0};
        blasius_cblas_dscal(1, 2.0, x, 1);
    });
    REQUIRE(result.aborted);
    REQUIRE(result.output.find("cblas_dscal") != std::string::npos);
    REQUIRE(result.output.find(GAP_ACTIVE_LIB) != std::string::npos);
}
#endif
// NOLINTEND(concurrency-mt-unsafe)
// NOLINTEND(bugprone-unchecked-optional-access)
