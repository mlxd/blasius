// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_swap.cpp
 * @brief Swap: prepare-then-publish, retained symbol tables, per-width
 *        independence, introspection, and calls racing Swaps.
 *
 * Built as its own executable so the `tsan` preset can run it under
 * ThreadSanitizer (ctest -L swap).
 */
// NOLINTBEGIN(concurrency-mt-unsafe): the test sets and reads the process environment on the Catch2 thread, before the code under test reads it
// The tests spell their 64-bit indices `long long`.
#define BLASIUS_INT64 long long
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "blasius/blasius.h"
#include "dispatch_table.hpp"

using namespace blasius;
namespace cfg = blasius::config;

#ifndef SWAP_PROVIDER_A
#error "SWAP_PROVIDER_A / SWAP_PROVIDER_B must name the swap fixture libraries"
#endif

namespace {

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;

/** @brief Fixture A is tag 1, B is tag 2; tag 0 means "no recognisable provider". */
int tagOf(double result, double per_tag) {
    if (result == per_tag) { return 1; }
    if (result == 2 * per_tag) { return 2; }
    return 0;
}

cfg::ProviderConfig fixture(int tag, cfg::IndexWidth width) {
    return {
        .lib_path = tag == 1 ? SWAP_PROVIDER_A : SWAP_PROVIDER_B,
        .prefix = "fx_",
        .suffix = width == ILP64 ? "64_" : "",
        .index_width = width,
    };
}

const double kOnes[3] = {1.0, 1.0, 1.0};

/** @brief Which fixture served each call: ddot returns 3 * tag, dgesv 100 * tag. */
int ddotTag(cfg::IndexWidth width) {
    const double r = width == ILP64 ? cblas_ddot_64(3, kOnes, 1, kOnes, 1) : cblas_ddot(3, kOnes, 1, kOnes, 1);
    return tagOf(r, 3.0);
}

int dgesvTag(cfg::IndexWidth width) {
    double a = 1.0;
    double b = 1.0;
    const long long r = [&]() -> long long {
        if (width == ILP64) {
            long long ipiv = 0;
            return LAPACKE_dgesv_64(101, 1, 1, &a, 1, &ipiv, &b, 1);
        }
        int ipiv = 0;
        return LAPACKE_dgesv(101, 1, 1, &a, 1, &ipiv, &b, 1);
    }();
    return tagOf(static_cast<double>(r), 100.0);
}

/** @brief Puts the process-wide table back to empty between test cases. */
struct GlobalTableGuard {
    GlobalTableGuard() { DispatchTable::instance().reset(); }
    ~GlobalTableGuard() { DispatchTable::instance().reset(); }
    GlobalTableGuard(const GlobalTableGuard&) = delete;
    GlobalTableGuard(GlobalTableGuard&&) = delete;
    GlobalTableGuard& operator=(const GlobalTableGuard&) = delete;
    GlobalTableGuard& operator=(GlobalTableGuard&&) = delete;
};

} // namespace

TEST_CASE("A failed Swap keeps the old provider serving", "[swap]") {
    GlobalTableGuard guard;
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    const auto swaps = table.slotInfo(LP64).swap_count;

    SECTION("library that fails to open") {
        auto missing = fixture(2, LP64);
        missing.lib_path = "libblasius_no_such_provider.so";
        REQUIRE(toStatus(table.swap(missing)) == Status::LibraryNotFound);
    }
    SECTION("library that opens but does not respond") {
        auto silent = fixture(2, LP64);
        silent.prefix = "nope_";
        REQUIRE(toStatus(table.swap(silent)) == Status::SymbolNotFound);
    }
    SECTION("empty configuration") { REQUIRE(toStatus(table.swap(cfg::ProviderConfig{})) == Status::InvalidConfig); }

    REQUIRE(table.hasProvider(LP64));
    REQUIRE(ddotTag(LP64) == 1);
    REQUIRE(dgesvTag(LP64) == 1);
    REQUIRE(table.slotInfo(LP64).library_path == SWAP_PROVIDER_A);
    REQUIRE(table.slotInfo(LP64).swap_count == swaps);
}

TEST_CASE("Swapping one width never moves the other", "[swap]") {
    GlobalTableGuard guard;
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.swap(fixture(2, ILP64)).has_value());
    REQUIRE(ddotTag(LP64) == 1);
    REQUIRE(ddotTag(ILP64) == 2);

    const auto ilp64_swaps = table.slotInfo(ILP64).swap_count;
    REQUIRE(table.swap(fixture(2, LP64)).has_value());
    REQUIRE(ddotTag(LP64) == 2);
    REQUIRE(ddotTag(ILP64) == 2);
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(ddotTag(ILP64) == 2);
    REQUIRE(dgesvTag(ILP64) == 2);
    REQUIRE(table.slotInfo(ILP64).swap_count == ilp64_swaps);

    const auto lp64_swaps = table.slotInfo(LP64).swap_count;
    REQUIRE(table.swap(fixture(1, ILP64)).has_value());
    REQUIRE(ddotTag(ILP64) == 1);
    REQUIRE(ddotTag(LP64) == 1);
    REQUIRE(table.slotInfo(LP64).swap_count == lp64_swaps);
}

TEST_CASE("Swap back to a retained provider performs no dlsym", "[swap]") {
    GlobalTableGuard guard;
    auto& table = DispatchTable::instance();

    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(ddotTag(LP64) == 1);
    REQUIRE(dgesvTag(LP64) == 1);
    REQUIRE(table.swap(fixture(2, LP64)).has_value());
    REQUIRE(ddotTag(LP64) == 2);

    const auto before = detail::symbolLookupCount();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(ddotTag(LP64) == 1);
    REQUIRE(dgesvTag(LP64) == 1);
    REQUIRE(detail::symbolLookupCount() == before);

    // A routine never called on A is still filled lazily, once.
    REQUIRE(table.lookup("cblas_ddot", LP64).fn != nullptr);
    REQUIRE(detail::symbolLookupCount() == before);
}

TEST_CASE("Slot introspection reports the Active provider per width", "[swap]") {
    GlobalTableGuard guard;
    auto& table = DispatchTable::instance();

    const auto lp64_before = table.slotInfo(LP64).swap_count;
    REQUIRE_FALSE(table.slotInfo(LP64).active);

    REQUIRE(table.swap(fixture(2, LP64)).has_value());
    REQUIRE(table.swap(fixture(1, ILP64)).has_value());
    REQUIRE(table.swap(fixture(2, ILP64)).has_value());

    const auto lp = table.slotInfo(LP64);
    REQUIRE(lp.active);
    REQUIRE(lp.library_path == SWAP_PROVIDER_B);
    REQUIRE(lp.provider_name == std::string{SWAP_PROVIDER_B}.substr(std::string{SWAP_PROVIDER_B}.find_last_of('/') + 1));
    REQUIRE(lp.prefix == "fx_");
    REQUIRE(lp.suffix.empty());
    REQUIRE(lp.binding_mode == BindingMode::RuntimeLoad);
    REQUIRE(lp.thread_control == ThreadControlKind::OpenBLAS);
    REQUIRE(lp.swap_count == lp64_before + 1);

    const auto ilp = table.slotInfo(ILP64);
    REQUIRE(ilp.active);
    REQUIRE(ilp.library_path == SWAP_PROVIDER_B);
    REQUIRE(ilp.suffix == "64_");
    REQUIRE(ilp.thread_control == ThreadControlKind::OpenBLAS);

    table.reset();
    REQUIRE_FALSE(table.slotInfo(LP64).active);
    REQUIRE(table.slotInfo(LP64).swap_count == lp.swap_count);
}

namespace {
std::atomic<int> g_hook_runs{0};
std::atomic<int> g_hook_first_prepares{0};
std::atomic<bool> g_hook_fail{false};

Outcome countingHook(detail::PrepareContext& ctx) {
    // Runs after open: the library is loaded, nothing is published yet.
    REQUIRE(ctx.incoming.loader.isLoaded());
    g_hook_runs.fetch_add(1);
    if (ctx.first_prepare) { g_hook_first_prepares.fetch_add(1); }
    if (g_hook_fail.load()) { return fail(Status::ProviderFailure); }
    return {};
}
} // namespace

TEST_CASE("Prepare steps are named and take inserted hooks", "[swap][prepare]") {
    DispatchTable table;
    using Steps = std::vector<std::string_view>;
    REQUIRE(table.prepareSteps() ==
            Steps{"refuse_conflicts", "preload_runtime", "open", "prime", "rebind", "init", "lapacke_source", "check_responds",
                  "detect_thread_control", "gap_fallback", "refuse_runtime", "apply_thread_count", "apply_nancheck"});

    REQUIRE(toStatus(table.insertPrepareStep("no_such_step", {"hook", true, &countingHook})) == Status::InvalidConfig);
    REQUIRE(table.insertPrepareStep("open", {"hook", true, &countingHook}).has_value());
    REQUIRE(table.prepareSteps() ==
            Steps{"refuse_conflicts", "preload_runtime", "open", "hook", "prime", "rebind", "init", "lapacke_source", "check_responds",
                  "detect_thread_control", "gap_fallback", "refuse_runtime", "apply_thread_count", "apply_nancheck"});

    g_hook_runs = 0;
    g_hook_first_prepares = 0;
    g_hook_fail = false;
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.swap(fixture(2, LP64)).has_value());
    REQUIRE(table.swap(fixture(1, LP64)).has_value()); // swap back: every-swap step runs again
    REQUIRE(g_hook_runs == 3);
    REQUIRE(g_hook_first_prepares == 2);

    // A failing step fails the Swap and the Active provider stays.
    g_hook_fail = true;
    REQUIRE(toStatus(table.swap(fixture(2, LP64))) == Status::ProviderFailure);
    REQUIRE(table.slotInfo(LP64).library_path == SWAP_PROVIDER_A);
    using ddot_t = double(const int, const double*, const int, const double*, const int);
    REQUIRE(table.lookup("cblas_ddot", LP64).as<ddot_t>()(3, kOnes, 1, kOnes, 1) == 3.0);
}

TEST_CASE("Requested thread count is applied at prepare", "[swap][thread_control]") {
    DispatchTable table;
    REQUIRE(table.setNumThreads(5).has_value());
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.providerNumThreads(LP64) == 5);
    REQUIRE(table.setNumThreads(3).has_value());
    REQUIRE(table.swap(fixture(2, LP64)).has_value());
    REQUIRE(table.providerNumThreads(LP64) == 3);
}

#if defined(__unix__) || defined(__APPLE__)
TEST_CASE("Concurrent first calls run the lazy Default search once", "[swap][default]") {
    GlobalTableGuard guard;
    auto& table = DispatchTable::instance();
    setenv("BLASIUS_BLAS_LIB", SWAP_PROVIDER_B, 1);
    setenv("BLASIUS_BLAS_PREFIX", "fx_", 1);
    setenv("BLASIUS_BLAS_SUFFIX", "", 1);
    setenv("BLASIUS_INDEX_WIDTH", "lp64", 1);

    const auto before = table.slotInfo(LP64).swap_count;
    constexpr int kThreads = 6;
    std::atomic<int> wrong{0};
    std::atomic<bool> go{false};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int i = 0; i < kThreads; ++i) {
        threads.emplace_back([&] {
            while (!go.load()) {}
            if (ddotTag(LP64) != 2) { wrong.fetch_add(1); }
        });
    }
    go = true;
    for (auto& t : threads) {
        t.join();
    }
    REQUIRE(wrong == 0);
    REQUIRE(table.slotInfo(LP64).swap_count == before + 1);

    unsetenv("BLASIUS_BLAS_LIB");
    unsetenv("BLASIUS_BLAS_PREFIX");
    unsetenv("BLASIUS_BLAS_SUFFIX");
    unsetenv("BLASIUS_INDEX_WIDTH");
}
#endif

namespace {

/**
 * @brief One round of the race: workers hammer both widths on every routine while the calling
 *        thread Swaps `swapped` back and forth; `pinned` stays on provider A throughout and must
 *        never be seen to move.
 */
void raceSwaps(cfg::IndexWidth swapped, cfg::IndexWidth pinned) {
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fixture(1, swapped)).has_value());
    REQUIRE(table.swap(fixture(1, pinned)).has_value());

    constexpr int kWorkers = 4;
    constexpr int kSwaps = 400;
    constexpr int kSwapsPerCheckpoint = 25;
    // How long the Swapper waits for worker progress before failing the test.
    // Only a worker stuck in a call should get near it, not a loaded machine.
    constexpr auto kStallLimit = std::chrono::seconds(60);
    std::atomic<bool> stop{false};
    std::atomic<int> started{0};  // workers that have finished a first round
    std::atomic<long> calls{0};   // worker rounds finished so far
    std::atomic<long> foreign{0}; // a result from neither provider
    std::atomic<long> pinned_moved{0};

    std::vector<std::thread> workers;
    // Stops and joins the workers however this scope is left, so a throw on
    // the Swapper side fails the test rather than terminating in ~thread.
    class JoinWorkers {
      public:
        JoinWorkers(std::atomic<bool>& stop, std::vector<std::thread>& threads) : stop_(stop), threads_(threads) {}
        JoinWorkers(const JoinWorkers&) = delete;
        JoinWorkers(JoinWorkers&&) = delete;
        JoinWorkers& operator=(const JoinWorkers&) = delete;
        JoinWorkers& operator=(JoinWorkers&&) = delete;
        ~JoinWorkers() {
            stop_ = true;
            for (auto& t : threads_) {
                if (t.joinable()) { t.join(); }
            }
        }

      private:
        std::atomic<bool>& stop_;
        std::vector<std::thread>& threads_;
    } const join_workers{stop, workers};
    workers.reserve(kWorkers);
    for (int w = 0; w < kWorkers; ++w) {
        workers.emplace_back([&] {
            bool first = true;
            while (!stop.load(std::memory_order_relaxed)) {
                if (ddotTag(swapped) == 0 || dgesvTag(swapped) == 0) { foreign.fetch_add(1); }
                if (ddotTag(pinned) != 1 || dgesvTag(pinned) != 1) { pinned_moved.fetch_add(1); }
                calls.fetch_add(1, std::memory_order_relaxed);
                if (first) {
                    started.fetch_add(1);
                    first = false;
                }
            }
        });
    }

    // The whole Swap loop takes about a millisecond, less than a loaded
    // machine can take to schedule a new thread, so the race is made to
    // happen rather than hoped for: Swapping starts once every worker is
    // calling, and the Swapper waits for a further worker call to finish
    // every kSwapsPerCheckpoint Swaps and once more after the last, so calls
    // overlap the Swaps from first to last. A wait that sees no worker
    // progress for kStallLimit gives up and fails the test instead of hanging.
    bool stalled = false;
    const auto waitFor = [&](auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + kStallLimit;
        while (!ready()) {
            if (std::chrono::steady_clock::now() >= deadline) {
                stalled = true;
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    };
    long seen = 0;
    const auto checkpoint = [&] {
        if (!waitFor([&] { return calls.load(std::memory_order_relaxed) != seen; })) { return false; }
        seen = calls.load(std::memory_order_relaxed);
        return true;
    };

    // Swapper. After each Swap returns, this thread's next call must reach the
    // provider just published; failed Swaps must leave it where it was.
    long stale_after_swap = 0;
    int current = 1;
    if (waitFor([&] { return started.load() == kWorkers; })) { seen = calls.load(std::memory_order_relaxed); }
    for (int i = 0; !stalled && i < kSwaps; ++i) {
        if (i % kSwapsPerCheckpoint == 0 && !checkpoint()) { break; }
        const int next = 3 - current;
        if (i % 50 == 25) {
            auto missing = fixture(next, swapped);
            missing.lib_path = "libblasius_no_such_provider.so";
            if (toStatus(table.swap(missing)) != Status::LibraryNotFound) { ++stale_after_swap; }
        } else if (i % 50 == 40) {
            blasius_set_num_threads(1 + (i % 4));
        } else {
            if (!table.swap(fixture(next, swapped)).has_value()) { ++stale_after_swap; }
            current = next;
        }
        if (ddotTag(swapped) != current || dgesvTag(swapped) != current) { ++stale_after_swap; }
        std::this_thread::yield();
    }
    if (!stalled) { checkpoint(); }

    stop = true;
    for (auto& t : workers) {
        t.join();
    }

    // A thread that starts after the last Swap returned sees its provider.
    int fresh_tag = 0;
    std::thread([&] { fresh_tag = (ddotTag(swapped) * 10) + dgesvTag(swapped); }).join();

    INFO("worker calls: " << calls.load() << ", workers started: " << started.load());
    // A stall means workers made no progress for kStallLimit: a hung call.
    REQUIRE_FALSE(stalled);
    REQUIRE(calls > 0);
    REQUIRE(foreign == 0);
    REQUIRE(pinned_moved == 0);
    REQUIRE(stale_after_swap == 0);
    REQUIRE(fresh_tag == current * 11);
}

} // namespace

TEST_CASE("Calls racing Swaps reach one of the two providers", "[swap][race]") {
    GlobalTableGuard guard;
    SECTION("swapping LP64, ILP64 pinned") { raceSwaps(LP64, ILP64); }
    SECTION("swapping ILP64, LP64 pinned") { raceSwaps(ILP64, LP64); }
}

// ---------------------------------------------------------------- lookups

namespace {

using ddot_t = double(const int, const double*, const int, const double*, const int);
using ddot64_t = double(const long long, const double*, const long long, const double*, const long long);
using threads_t = int();

double callDdot(const Lookup& l) { return l.as<ddot_t>()(3, kOnes, 1, kOnes, 1); }

} // namespace

TEST_CASE("A spec lookup pointer keeps calling its provider after a Swap", "[lookup][swap]") {
    GlobalTableGuard guard;
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());

    const auto a = table.lookup("cblas_ddot", LP64);
    REQUIRE(a.status == Status::Ok);
    REQUIRE(a.found());
    REQUIRE(callDdot(a) == 3.0);

    REQUIRE(table.swap(fixture(2, LP64)).has_value());
    REQUIRE(ddotTag(LP64) == 2);
    REQUIRE(callDdot(a) == 3.0); // still provider A

    const auto b = table.lookup("cblas_ddot", LP64);
    REQUIRE(b.fn != a.fn);
    REQUIRE(callDdot(b) == 6.0);

    // Swapping back and unpublishing change nothing about either pointer.
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.lookup("cblas_ddot", LP64).fn == a.fn);
    table.reset();
    REQUIRE(callDdot(a) == 3.0);
    REQUIRE(callDdot(b) == 6.0);
}

TEST_CASE("A spec lookup follows the width and reports what it could not do", "[lookup]") {
    GlobalTableGuard guard;
    auto& table = DispatchTable::instance();

    // Nothing Active: the lookup runs first-use resolution, as a call would,
    // so it returns what the first call would run:
    // here a Consumer default's provider, the only one configured.
    REQUIRE_FALSE(table.hasProvider(LP64));
    std::string storage;
    const auto parsed = provider_spec::parse(std::string{SWAP_PROVIDER_B} + ",prefix=fx_", storage);
    REQUIRE(parsed.has_value());
    const provider_spec& spec = *parsed;
    REQUIRE(cfg::process_resolver().provider(cfg::tier::consumer_default, cfg::slot::dense_lp64, spec).code == blasius::status::ok);
    const auto first = table.lookup("cblas_ddot", LP64);
    REQUIRE(first.status == Status::Ok);
    REQUIRE(callDdot(first) == 6.0);
    REQUIRE(table.slotInfo(LP64).library_path == SWAP_PROVIDER_B);

    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.swap(fixture(2, ILP64)).has_value());
    const auto lp = table.lookup("cblas_ddot", LP64);
    const auto ilp = table.lookup("cblas_ddot", ILP64);
    REQUIRE(callDdot(lp) == 3.0);
    REQUIRE(ilp.as<ddot64_t>()(3, kOnes, 1, kOnes, 1) == 6.0);

    // Not served by the provider, not a dispatched name, not anything.
    REQUIRE(table.lookup("cblas_no_such_routine", LP64).status == Status::SymbolNotFound);
    REQUIRE_FALSE(table.lookup("cblas_no_such_routine", LP64).found());
}

TEST_CASE("Named lookup prepares a provider without publishing it", "[lookup][named]") {
    // A private table, so the opens counted below are this table's.
    DispatchTable table;
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    const auto info = table.slotInfo(LP64);
    REQUIRE(info.swap_count == 1);

    const auto opens = detail::libraryOpenCount();
    const auto b = table.lookupNamed(fixture(2, LP64), "cblas_ddot");
    REQUIRE(b.status == Status::Ok);
    REQUIRE(b.detail.empty());
    REQUIRE(callDdot(b) == 6.0);
    REQUIRE(detail::libraryOpenCount() == opens + 1); // B was opened by the lookup

    // A stays Active and the Swap counter does not move.
    const auto after = table.slotInfo(LP64);
    REQUIRE(after.library_path == SWAP_PROVIDER_A);
    REQUIRE(after.swap_count == info.swap_count);
    REQUIRE(after.last_failure_status == info.last_failure_status);
    REQUIRE(callDdot(table.lookup("cblas_ddot", LP64)) == 3.0);

    // The other width is untouched, and has nothing Active.
    REQUIRE_FALSE(table.hasProvider(ILP64));
    REQUIRE(table.slotInfo(ILP64).swap_count == 0);

    // The same provider again hits its retained table: same pointer, no
    // reopen, no further symbol lookup.
    const auto lookups = detail::symbolLookupCount();
    const auto again = table.lookupNamed(fixture(2, LP64), "cblas_ddot");
    REQUIRE(again.fn == b.fn);
    REQUIRE(detail::libraryOpenCount() == opens + 1);
    REQUIRE(detail::symbolLookupCount() == lookups);

    // Another routine fills lazily, from B.
    const auto gesv = table.lookupNamed(fixture(2, LP64), "LAPACKE_dgesv");
    REQUIRE(gesv.found());
    REQUIRE(table.slotInfo(LP64).swap_count == info.swap_count);

    // A Swap to B afterwards reuses what the lookup prepared, and the pointer
    // named lookup returned is the one dispatch now calls.
    REQUIRE(table.swap(fixture(2, LP64)).has_value());
    REQUIRE(detail::libraryOpenCount() == opens + 1);
    REQUIRE(table.lookup("cblas_ddot", LP64).fn == b.fn);
    REQUIRE(table.slotInfo(LP64).swap_count == info.swap_count + 1);
}

TEST_CASE("Named lookup does not move the dispatching stubs", "[lookup][named]") {
    GlobalTableGuard guard;
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    const auto swaps = table.slotInfo(LP64).swap_count;
    REQUIRE(callDdot(table.lookupNamed(fixture(2, LP64), "cblas_ddot")) == 6.0);
    REQUIRE(ddotTag(LP64) == 1);
    REQUIRE(dgesvTag(LP64) == 1);
    REQUIRE(table.slotInfo(LP64).swap_count == swaps);
}

TEST_CASE("Named lookup works with no provider Active, and leaves it so", "[lookup][named]") {
    DispatchTable table;
    const auto b = table.lookupNamed(fixture(2, ILP64), "cblas_ddot");
    REQUIRE(b.status == Status::Ok);
    REQUIRE(b.as<ddot64_t>()(3, kOnes, 1, kOnes, 1) == 6.0);
    REQUIRE_FALSE(table.hasProvider(ILP64));
    REQUIRE_FALSE(table.hasProvider(LP64));
    REQUIRE(table.slotInfo(ILP64).swap_count == 0);
}

TEST_CASE("Named lookup of a provider that cannot be prepared changes nothing", "[lookup][named]") {
    GlobalTableGuard guard;
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    const auto info = table.slotInfo(LP64);

    SECTION("library that fails to open") {
        auto missing = fixture(2, LP64);
        missing.lib_path = "libblasius_no_such_provider.so";
        const auto r = table.lookupNamed(missing, "cblas_ddot");
        REQUIRE(r.status == Status::LibraryNotFound);
        REQUIRE_FALSE(r.found());
        REQUIRE(r.detail.find("open") != std::string::npos);
    }
    SECTION("library that opens but does not respond") {
        auto silent = fixture(2, LP64);
        silent.prefix = "nope_";
        const auto r = table.lookupNamed(silent, "cblas_ddot");
        REQUIRE(r.status == Status::SymbolNotFound);
        REQUIRE_FALSE(r.found());
        REQUIRE(r.detail.find("check_responds") != std::string::npos);
    }
    SECTION("empty configuration") {
        const auto r = table.lookupNamed(cfg::ProviderConfig{}, "cblas_ddot");
        REQUIRE(r.status == Status::InvalidConfig);
        REQUIRE_FALSE(r.found());
    }

    // The Active provider, the counter and the Slot's failure record: as they were.
    const auto after = table.slotInfo(LP64);
    REQUIRE(after.library_path == info.library_path);
    REQUIRE(after.swap_count == info.swap_count);
    REQUIRE(after.last_failure_status == info.last_failure_status);
    REQUIRE(after.last_failure == info.last_failure);
    REQUIRE(ddotTag(LP64) == 1);
}

TEST_CASE("Named lookup runs every prepare step, hooks included", "[lookup][named][prepare]") {
    DispatchTable table;
    REQUIRE(table.insertPrepareStep("open", {"hook", true, &countingHook}).has_value());
    g_hook_runs = 0;
    g_hook_first_prepares = 0;
    g_hook_fail = false;

    REQUIRE(table.lookupNamed(fixture(1, LP64), "cblas_ddot").found());
    REQUIRE(g_hook_runs == 1);
    REQUIRE(g_hook_first_prepares == 1);

    // A step that refuses (as provider isolation's do) is the lookup's status.
    g_hook_fail = true;
    const auto refused = table.lookupNamed(fixture(2, LP64), "cblas_ddot");
    REQUIRE(refused.status == Status::ProviderFailure);
    REQUIRE(refused.detail.find("hook") != std::string::npos);
    REQUIRE_FALSE(refused.found());
    REQUIRE_FALSE(table.hasProvider(LP64));
    REQUIRE(table.slotInfo(LP64).last_failure_status == Status::Ok);

    // Nothing was retained for the refused provider: it prepares afresh.
    g_hook_fail = false;
    g_hook_first_prepares = 0;
    REQUIRE(table.lookupNamed(fixture(2, LP64), "cblas_ddot").found());
    REQUIRE(g_hook_first_prepares == 1);
}

TEST_CASE("Named lookup applies the requested thread count to the provider", "[lookup][named][thread_control]") {
    DispatchTable table;
    REQUIRE(table.setNumThreads(5).has_value());
    REQUIRE(table.lookupNamed(fixture(1, LP64), "cblas_ddot").found());
    // The fixture's thread-control getter, mangled like any provider symbol.
    const auto get = table.lookupNamed(fixture(1, LP64), "openblas_get_num_threads");
    REQUIRE(get.found());
    REQUIRE(get.as<threads_t>()() == 5);
    REQUIRE(table.slotInfo(LP64).swap_count == 0);
}

TEST_CASE("Raw lookup returns the provider's symbol verbatim", "[lookup][raw]") {
    GlobalTableGuard guard;
    auto& table = DispatchTable::instance();

    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    const auto plain = table.lookupRaw("openblas_get_num_threads", LP64);
    REQUIRE(plain.status == Status::Ok);
    REQUIRE(plain.as<threads_t>()() == 1001); // A's own export, not the mangled one

    // No mangling is applied: the prefixed spelling is a different name.
    const auto prefixed = table.lookupRaw("fx_openblas_get_num_threads", LP64);
    REQUIRE(prefixed.found());
    REQUIRE(prefixed.fn != plain.fn);
    REQUIRE(table.lookupRaw("no_such_symbol", LP64).status == Status::SymbolNotFound);
    REQUIRE_FALSE(table.lookupRaw("no_such_symbol", LP64).found());
    // The symbol table is not involved: a dispatched name without its prefix is not found.
    REQUIRE_FALSE(table.lookupRaw("cblas_ddot", LP64).found());
    REQUIRE(table.lookupRaw("fx_cblas_ddot", LP64).fn == table.lookup("cblas_ddot", LP64).fn);

    // Pinned like a spec lookup.
    REQUIRE(table.swap(fixture(2, LP64)).has_value());
    REQUIRE(plain.as<threads_t>()() == 1001);
    REQUIRE(table.lookupRaw("openblas_get_num_threads", LP64).as<threads_t>()() == 1002);
}

TEST_CASE("Concurrent named lookups and Swaps agree on every pointer", "[lookup][race]") {
    GlobalTableGuard guard;
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    void* const pa = table.lookup("cblas_ddot", LP64).fn;
    void* const pb = table.lookupNamed(fixture(2, LP64), "cblas_ddot").fn;
    REQUIRE(pa != nullptr);
    REQUIRE(pb != nullptr);
    REQUIRE(pa != pb);

    constexpr int kWorkers = 4;
    constexpr int kSwaps = 300;
    std::atomic<bool> stop{false};
    std::atomic<long> calls{0};
    std::atomic<long> wrong{0};

    std::vector<std::thread> workers;
    workers.reserve(kWorkers);
    for (int w = 0; w < kWorkers; ++w) {
        workers.emplace_back([&, w] {
            long n = 0;
            while (!stop.load(std::memory_order_relaxed)) {
                // Named lookups: the same two pointers however A and B are swapped.
                if (table.lookupNamed(fixture(1, LP64), "cblas_ddot").fn != pa) { wrong.fetch_add(1); }
                if (table.lookupNamed(fixture(2, LP64), "cblas_ddot").fn != pb) { wrong.fetch_add(1); }
                // The ILP64 Slot has its own tables; first lookups there race too.
                if (table.lookupNamed(fixture(1 + (w % 2), ILP64), "cblas_ddot").status != Status::Ok) { wrong.fetch_add(1); }
                // Spec lookups return one of the two, and each keeps calling its own.
                const auto spec = table.lookup("cblas_ddot", LP64);
                if (spec.fn != pa && spec.fn != pb) { wrong.fetch_add(1); }
                if (callDdot(spec) != (spec.fn == pa ? 3.0 : 6.0)) { wrong.fetch_add(1); }
                ++n;
            }
            calls.fetch_add(n);
        });
    }

    int current = 1;
    for (int i = 0; i < kSwaps; ++i) {
        const int next = 3 - current;
        if (!table.swap(fixture(next, LP64)).has_value()) { wrong.fetch_add(1); }
        current = next;
        if (table.slotInfo(LP64).library_path != (current == 1 ? SWAP_PROVIDER_A : SWAP_PROVIDER_B)) { wrong.fetch_add(1); }
        std::this_thread::yield();
    }
    stop = true;
    for (auto& t : workers) {
        t.join();
    }

    INFO("worker rounds: " << calls.load());
    REQUIRE(calls > 0);
    REQUIRE(wrong == 0);
    // Named lookups never published anything on the ILP64 Slot.
    REQUIRE_FALSE(table.hasProvider(ILP64));
}
// NOLINTEND(concurrency-mt-unsafe)
