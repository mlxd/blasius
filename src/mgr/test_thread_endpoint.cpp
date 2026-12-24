// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_thread_endpoint.cpp
 * @brief The thread endpoint over fixture providers: one requested count,
 *        re-applied on every calling thread, per family.
 *
 * The fixture (test_provider_threads.c) records every setter it is given, per thread for the
 * setters that act on the calling thread, so a call through BLASius's stubs can be checked for what
 * reached the provider on the thread that made it. Calls go through the process-wide table, as a
 * Consumer's do; ThreadSanitizer runs this executable with the swap tests.
 */
#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <dlfcn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "blasius/blasius.h"
#include "blasius_test_nocore.h"
#include "dispatch_table.hpp"
#include "test_presets.hpp"
#include "thread_control.hpp"

#ifndef TEST_THREADS_LIB_A
#error "TEST_THREADS_LIB_A must be defined to the fixture library path"
#endif
#ifndef TEST_THREADS_LIB_B
#error "TEST_THREADS_LIB_B must be defined to the second fixture library path"
#endif

using namespace blasius;
namespace cfg = blasius::config;

namespace {

/** @brief The fixture's recording kinds (test_provider_threads.c). */
enum Kind : std::uint8_t { kOpenblas = 0, kMkl, kOmp, kBliGlobal, kBliLocal, kFla, kAccel, kKinds };

/** @brief One fixture library mapped by the test, for reading back what its setters recorded. */
class Fixture {
  public:
    explicit Fixture(const char* path) : handle_(dlopen(path, RTLD_NOW | RTLD_LOCAL)) {
        REQUIRE(handle_ != nullptr);
        read_ = reinterpret_cast<int (*)(int)>(dlsym(handle_, "fxt_read"));
        calls_ = reinterpret_cast<int (*)(int)>(dlsym(handle_, "fxt_calls"));
        reset_ = reinterpret_cast<void (*)()>(dlsym(handle_, "fxt_reset"));
        model_ = reinterpret_cast<void (*)(int)>(dlsym(handle_, "fxt_set_model"));
        REQUIRE(read_ != nullptr);
        reset();
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    Fixture(Fixture&&) = delete;
    Fixture& operator=(Fixture&&) = delete;
    ~Fixture() = default; // the library stays mapped: BLASius's provider table still holds it

    /** @brief What the setter of `kind` left, on the calling thread for the per-thread kinds. */
    [[nodiscard]] int read(Kind kind) const { return read_(kind); }
    /** @brief How many times the setter of `kind` ran on any thread. */
    [[nodiscard]] int calls(Kind kind) const { return calls_(kind); }
    /** @brief Whether any setter has run. */
    [[nodiscard]] bool anyCalls() const {
        for (int k = 0; k < kKinds; ++k) {
            if (calls_(k) != 0) { return true; }
        }
        return false;
    }
    void reset() const { reset_(); }
    void setModel(int model) const { model_(model); }
    /** @brief Change the provider's own OpenBLAS-style count directly, as a Consumer or the environment would. */
    void setOwnCount(int n) const {
        auto* const set_own = reinterpret_cast<void (*)(int)>(dlsym(handle_, "fxt_openblas_set_num_threads"));
        REQUIRE(set_own != nullptr);
        set_own(n);
    }

  private:
    void* handle_;
    int (*read_)(int){nullptr};
    int (*calls_)(int){nullptr};
    void (*reset_)(){nullptr};
    void (*model_)(int){nullptr};
};

/** @brief The fixture as a provider at `width`, in `family` (the preset's `thread_control`). */
cfg::ProviderConfig provider(const char* path, presets::ThreadControl family, cfg::IndexWidth width = cfg::IndexWidth::LP64) {
    cfg::ProviderConfig c{.lib_path = path, .prefix = "fxt_", .suffix = width == cfg::IndexWidth::ILP64 ? "64_" : "", .index_width = width};
    c.thread_control = family;
    c.openmp_family = presets::OpenMpFamily::Intel;
    return c;
}

/** @brief A level-1 call through the stub on the calling thread: the dispatch every Consumer call goes through. */
void callThroughStub() {
    const std::array<double, 2> x{1.0, 2.0};
    REQUIRE(cblas_ddot(2, x.data(), 1, x.data(), 1) == 5.0);
}

/** @brief Run `fn` on a thread created now, and join it. */
template <class Fn>
void onNewThread(Fn fn) {
    std::thread t(fn);
    t.join();
}

/** @brief A clean process-wide table with `cfg` Active at LP64. */
DispatchTable& freshTable(const cfg::ProviderConfig& c) {
    auto& table = DispatchTable::instance();
    table.reset();
    REQUIRE(table.loadProvider(c).has_value());
    return table;
}

} // namespace

TEST_CASE("No count requested: no setter is ever called and get is 0", "[threads][endpoint]") {
    const Fixture fx(TEST_THREADS_LIB_A);
    for (const auto family : {
             presets::ThreadControl::Openblas,
             presets::ThreadControl::Mkl,
             presets::ThreadControl::Openmp,
             presets::ThreadControl::Aocl,
             presets::ThreadControl::Accelerate,
         }) {
        auto& table = freshTable(provider(TEST_THREADS_LIB_A, family));
        fx.reset();
        callThroughStub();
        onNewThread(callThroughStub);
        CHECK_FALSE(fx.anyCalls());
        CHECK(blasius_get_num_threads() == 0);
        CHECK(table.requestedThreads() == std::nullopt);
    }
    DispatchTable::instance().reset();
}

TEST_CASE("A thread created after set(3) runs with 3, per family", "[threads][endpoint]") {
    const Fixture fx(TEST_THREADS_LIB_A);
    SECTION("OpenBLAS pthreads: one process-wide call, nothing per thread") {
        freshTable(provider(TEST_THREADS_LIB_A, presets::ThreadControl::Openblas));
        fx.reset();
        REQUIRE(blasius_set_num_threads(3) == BLASIUS_STATUS_OK);
        CHECK(fx.read(kOpenblas) == 3);
        onNewThread([&] {
            callThroughStub();
            callThroughStub();
        });
        CHECK(fx.calls(kOpenblas) == 1);
        CHECK(fx.calls(kOmp) == 0);
    }
    SECTION("MKL INTEL/GNU: one process-wide call, nothing per thread") {
        freshTable(provider(TEST_THREADS_LIB_A, presets::ThreadControl::Mkl));
        fx.reset();
        REQUIRE(blasius_set_num_threads(3) == BLASIUS_STATUS_OK);
        onNewThread(callThroughStub);
        CHECK(fx.read(kMkl) == 3);
        CHECK(fx.calls(kMkl) == 1);
    }
    SECTION("OpenMP: omp_set_num_threads on each calling thread, once per generation") {
        freshTable(provider(TEST_THREADS_LIB_A, presets::ThreadControl::Openmp));
        fx.reset();
        REQUIRE(blasius_set_num_threads(3) == BLASIUS_STATUS_OK);
        CHECK(fx.calls(kOmp) == 1); // the setting thread applied it at once; no other thread has called yet
        int seen = -1;
        int calls_after_two = -1;
        onNewThread([&] {
            callThroughStub();
            callThroughStub();
            seen = fx.read(kOmp);
            calls_after_two = fx.calls(kOmp);
        });
        CHECK(seen == 3);
        CHECK(calls_after_two == 2); // the setting thread's, and this thread's one: the second call found the generation current
        CHECK(fx.calls(kOpenblas) == 0);
    }
    SECTION("AOCL: BLIS globally and locally, libflame after its getter") {
        freshTable(provider(TEST_THREADS_LIB_A, presets::ThreadControl::Aocl));
        fx.reset();
        REQUIRE(blasius_set_num_threads(3) == BLASIUS_STATUS_OK);
        CHECK(fx.read(kBliGlobal) == 3);
        int local = -1;
        int fla = -1;
        onNewThread([&] {
            callThroughStub();
            local = fx.read(kBliLocal);
            fla = fx.read(kFla);
        });
        CHECK(local == 3);
        CHECK(fla == 3);
    }
    SECTION("Accelerate: 1 is single-threaded, more is multi-threaded") {
        freshTable(provider(TEST_THREADS_LIB_A, presets::ThreadControl::Accelerate));
        fx.reset();
        int multi = -1;
        int single = -1;
        REQUIRE(blasius_set_num_threads(3) == BLASIUS_STATUS_OK);
        onNewThread([&] {
            callThroughStub();
            multi = fx.read(kAccel);
        });
        REQUIRE(blasius_set_num_threads(1) == BLASIUS_STATUS_OK);
        onNewThread([&] {
            callThroughStub();
            single = fx.read(kAccel);
        });
        CHECK(multi == 0);  // BLAS_THREADING_MULTI_THREADED
        CHECK(single == 1); // BLAS_THREADING_SINGLE_THREADED
    }
    DispatchTable::instance().reset();
}

TEST_CASE("A new count reaches a thread that already called", "[threads][endpoint]") {
    const Fixture fx(TEST_THREADS_LIB_A);
    freshTable(provider(TEST_THREADS_LIB_A, presets::ThreadControl::Openmp));
    fx.reset();
    REQUIRE(blasius_set_num_threads(3) == BLASIUS_STATUS_OK);
    std::atomic<int> stage{0};
    int first = -1;
    int second = -1;
    int before_call = -1;
    std::thread caller([&] {
        callThroughStub();
        first = fx.read(kOmp);
        stage.store(1);
        while (stage.load() != 2) {
            std::this_thread::yield();
        }
        before_call = fx.read(kOmp); // set elsewhere: this thread has not called since
        callThroughStub();
        second = fx.read(kOmp);
    });
    while (stage.load() != 1) {
        std::this_thread::yield();
    }
    REQUIRE(blasius_set_num_threads(2) == BLASIUS_STATUS_OK);
    stage.store(2);
    caller.join();
    CHECK(first == 3);
    CHECK(before_call == 3); // from the thread's next call, not before
    CHECK(second == 2);
    DispatchTable::instance().reset();
}

TEST_CASE("After a Swap, and a swap back to a retained provider with a stale count, the next call uses the requested count",
          "[threads][endpoint][swap]") {
    const Fixture a(TEST_THREADS_LIB_A);
    const Fixture b(TEST_THREADS_LIB_B);
    auto& table = freshTable(provider(TEST_THREADS_LIB_A, presets::ThreadControl::Openmp));
    a.reset();
    b.reset();
    REQUIRE(blasius_set_num_threads(3) == BLASIUS_STATUS_OK);
    callThroughStub();
    CHECK(a.read(kOmp) == 3);

    // Swap to B: its thread-local count is cold, and the publish bumps the generation.
    REQUIRE(table.loadProvider(provider(TEST_THREADS_LIB_B, presets::ThreadControl::Openmp)).has_value());
    callThroughStub();
    CHECK(b.read(kOmp) == 3);

    // A new count while B is Active; A is retained with 3.
    REQUIRE(blasius_set_num_threads(5) == BLASIUS_STATUS_OK);
    callThroughStub();
    CHECK(b.read(kOmp) == 5);
    CHECK(a.read(kOmp) == 3);

    // Back to A: stale (3), the next call re-applies 5. A thread that never called also gets 5.
    REQUIRE(table.loadProvider(provider(TEST_THREADS_LIB_A, presets::ThreadControl::Openmp)).has_value());
    callThroughStub();
    CHECK(a.read(kOmp) == 5);
    int fresh = -1;
    onNewThread([&] {
        callThroughStub();
        fresh = a.read(kOmp);
    });
    CHECK(fresh == 5);
    table.reset();
}

TEST_CASE("One count covers LP64 and ILP64", "[threads][endpoint]") {
    const Fixture fx(TEST_THREADS_LIB_A);
    auto& table = DispatchTable::instance();
    table.reset();
    REQUIRE(table.loadProvider(provider(TEST_THREADS_LIB_A, presets::ThreadControl::Openmp, cfg::IndexWidth::LP64)).has_value());
    REQUIRE(table.loadProvider(provider(TEST_THREADS_LIB_A, presets::ThreadControl::Openmp, cfg::IndexWidth::ILP64)).has_value());
    fx.reset();
    REQUIRE(blasius_set_num_threads(4) == BLASIUS_STATUS_OK);
    onNewThread([&] {
        const std::array<double, 2> x{1.0, 2.0};
        const std::array<long long, 1> n{2};
        // The ILP64 Slot is a Slot of its own: a call there re-applies on its own account.
        REQUIRE(cblas_ddot_64(n[0], x.data(), 1LL, x.data(), 1LL) == 5.0);
        CHECK(fx.read(kOmp) == 4);
    });
    table.reset();
}

TEST_CASE("get returns the requested count from any thread and never loads a provider", "[threads][endpoint]") {
    auto& table = DispatchTable::instance();
    table.reset();
    CHECK(blasius_get_num_threads() == 0);
    REQUIRE(blasius_set_num_threads(4) == BLASIUS_STATUS_OK);
    int seen = -1;
    onNewThread([&] { seen = blasius_get_num_threads(); });
    CHECK(seen == 4);
    CHECK_FALSE(table.hasProvider(cfg::IndexWidth::LP64));
    CHECK_FALSE(table.hasProvider(cfg::IndexWidth::ILP64));
    table.reset();
}

TEST_CASE("The effective count is never 0: requested, else the provider's own, else the physical cores", "[threads][endpoint]") {
    auto& table = DispatchTable::instance();
    const int cores = detail::physicalCoresInAffinity();
    SECTION("no provider and nothing requested: the physical cores, and nothing is loaded") {
        table.reset();
        CHECK(blasius_get_num_threads() == 0);
        CHECK(blasius_get_effective_num_threads() == cores);
        CHECK_FALSE(table.hasProvider(cfg::IndexWidth::LP64));
        CHECK_FALSE(table.hasProvider(cfg::IndexWidth::ILP64));
        CHECK(blasius_get_num_threads() == 0);
    }
    SECTION("a provider and nothing requested: its own count, and get stays 0") {
        const Fixture fx(TEST_THREADS_LIB_A);
        freshTable(provider(TEST_THREADS_LIB_A, presets::ThreadControl::Openblas));
        fx.reset();
        // The provider's count changes behind BLASius's back, as an environment variable or a Consumer's own call would.
        fx.setOwnCount(7);
        CHECK(blasius_get_effective_num_threads() == 7);
        int seen = -1;
        onNewThread([&] { seen = blasius_get_effective_num_threads(); });
        CHECK(seen == 7);
        CHECK(blasius_get_num_threads() == 0);
        CHECK(table.requestedThreads() == std::nullopt);
        CHECK(fx.calls(kOpenblas) == 1); // the query called no setter: only the test's own call is counted
        // A request wins over the provider's own count.
        REQUIRE(blasius_set_num_threads(3) == BLASIUS_STATUS_OK);
        CHECK(blasius_get_effective_num_threads() == 3);
        CHECK(blasius_get_num_threads() == 3);
        table.reset();
    }
}

TEST_CASE("threads = 0 is the physical cores in the affinity mask", "[threads][endpoint]") {
    const Fixture fx(TEST_THREADS_LIB_A);
    freshTable(provider(TEST_THREADS_LIB_A, presets::ThreadControl::Openblas));
    fx.reset();
    const int cores = detail::physicalCoresInAffinity();
    REQUIRE(cores >= 1);
    REQUIRE(blasius_set_num_threads(0) == BLASIUS_STATUS_OK);
    CHECK(fx.read(kOpenblas) == cores);
    CHECK(blasius_get_num_threads() == cores); // the resolved count, not 0
    DispatchTable::instance().reset();
}

TEST_CASE("SMT siblings count once", "[threads][endpoint]") {
    // CPUs 0..7 are the threads of four cores on one package, two per core.
    const auto topology = [](int cpu) -> std::optional<std::pair<int, int>> { return std::pair{0, cpu % 4}; };
    CHECK(detail::countPhysicalCores({0, 1, 2, 3, 4, 5, 6, 7}, topology) == 4);
    CHECK(detail::countPhysicalCores({0, 4}, topology) == 1);
    CHECK(detail::countPhysicalCores({0, 1}, topology) == 2);
    // Another package's core 0 is another core.
    const auto two_packages = [](int cpu) -> std::optional<std::pair<int, int>> { return std::pair{cpu / 4, cpu % 4}; };
    CHECK(detail::countPhysicalCores({0, 4}, two_packages) == 2);
    // A CPU of unknown topology counts as a core of its own, and the count is never 0.
    const auto unknown = [](int) -> std::optional<std::pair<int, int>> { return std::nullopt; };
    CHECK(detail::countPhysicalCores({0, 1, 2}, unknown) == 3);
    CHECK(detail::countPhysicalCores({}, unknown) == 1);
}

TEST_CASE("Introspection reports the family, the control kind and the serving runtime", "[threads][endpoint][introspect]") {
    const Fixture fx(TEST_THREADS_LIB_A);
    struct Row {
        presets::ThreadControl family;
        const char* name;
        ThreadControlKind kind;
        ThreadControlMode mode;
        bool runtime; /**< the fixture serves OpenMP itself, so its path is reported */
    };
    const std::array<Row, 5> rows{
        {
         {
                .family = presets::ThreadControl::Openblas,
                .name = "openblas",
                .kind = ThreadControlKind::OpenBLAS,
                .mode = ThreadControlMode::Count,
                .runtime = false,
            }, {
                .family = presets::ThreadControl::Mkl,
                .name = "mkl",
                .kind = ThreadControlKind::MKL,
                .mode = ThreadControlMode::Count,
                .runtime = false,
            }, {
                .family = presets::ThreadControl::Openmp,
                .name = "openmp",
                .kind = ThreadControlKind::OpenMP,
                .mode = ThreadControlMode::Count,
                .runtime = true,
            }, {
                .family = presets::ThreadControl::Aocl,
                .name = "aocl",
                .kind = ThreadControlKind::Aocl,
                .mode = ThreadControlMode::Count,
                .runtime = false,
            }, {
                .family = presets::ThreadControl::Accelerate,
                .name = "accelerate",
                .kind = ThreadControlKind::Accelerate,
                .mode = ThreadControlMode::OnOff,
                .runtime = false,
            }, },
    };
    for (const auto& row : rows) {
        INFO(row.name);
        auto& table = freshTable(provider(TEST_THREADS_LIB_A, row.family));
        const auto info = table.slotInfo(cfg::IndexWidth::LP64);
        CHECK(info.thread_control == row.kind);
        CHECK(info.thread_control_mode == row.mode);
        if (row.runtime) { CHECK(info.serving_runtime.find("test_provider_threads") != std::string::npos); }
    }

    SECTION("An OpenBLAS the fixture reports as OpenMP is OpenMP-controlled; a sequential one is none") {
        // The build model is read once, when a provider is first prepared: the second provider has
        // another identity (a stated OpenMP family) so that it is prepared afresh.
        const Fixture b(TEST_THREADS_LIB_B);
        b.setModel(2);
        auto& table = freshTable(provider(TEST_THREADS_LIB_B, presets::ThreadControl::Openblas));
        CHECK(table.slotInfo(cfg::IndexWidth::LP64).thread_control == ThreadControlKind::OpenMP);
        b.setModel(0);
        auto sequential = provider(TEST_THREADS_LIB_B, presets::ThreadControl::Openblas);
        sequential.openmp_family = presets::OpenMpFamily::Gnu;
        auto& seq = freshTable(sequential);
        CHECK(seq.slotInfo(cfg::IndexWidth::LP64).thread_control == ThreadControlKind::None);
        CHECK(seq.slotInfo(cfg::IndexWidth::LP64).thread_control_mode == ThreadControlMode::None);
    }
    SECTION("MKL TBB and sequential, and a provider with no control, are none") {
        auto tbb = provider(TEST_THREADS_LIB_A, presets::ThreadControl::Mkl);
        tbb.openmp_family = presets::OpenMpFamily::None; // `omp=none`: the TBB layer
        CHECK(freshTable(tbb).slotInfo(cfg::IndexWidth::LP64).thread_control_mode == ThreadControlMode::None);
        auto seq = provider(TEST_THREADS_LIB_A, presets::ThreadControl::Mkl);
        seq.threading = cfg::ThreadingBackend::Sequential;
        CHECK(freshTable(seq).slotInfo(cfg::IndexWidth::LP64).thread_control == ThreadControlKind::None);
        CHECK(freshTable(provider(TEST_THREADS_LIB_A, presets::ThreadControl::None)).slotInfo(cfg::IndexWidth::LP64).thread_control_mode ==
              ThreadControlMode::None);
        // The `serial` Shipped baseline states thread_control none, so a count is recorded and never applied.
        fx.reset();
        REQUIRE(blasius_set_num_threads(3) == BLASIUS_STATUS_UNSUPPORTED);
        CHECK(blasius_get_num_threads() == 3);
        CHECK_FALSE(fx.anyCalls());
    }
    DispatchTable::instance().reset();
}

TEST_CASE("A fork() child re-applies the requested count", "[threads][endpoint][fork]") {
    const Fixture fx(TEST_THREADS_LIB_A);
    freshTable(provider(TEST_THREADS_LIB_A, presets::ThreadControl::Openmp));
    fx.reset();
    REQUIRE(blasius_set_num_threads(3) == BLASIUS_STATUS_OK);
    callThroughStub();
    REQUIRE(fx.read(kOmp) == 3);
    // Models a runtime that forgets the count in the child (LLVM libomp does): wipe this thread's
    // value, leaving its generation current. Only the atfork bump makes the child re-apply.
    fx.reset();

    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        blasius_test_no_core_dumps();
        callThroughStub();
        _exit(fx.read(kOmp) == 3 ? 0 : 1);
    }
    int wstatus = 0;
    REQUIRE(waitpid(pid, &wstatus, 0) == pid);
    CHECK(WIFEXITED(wstatus));
    CHECK(WEXITSTATUS(wstatus) == 0);
    DispatchTable::instance().reset();
}

TEST_CASE("One thread sets while others call, through every family fixture", "[threads][endpoint][swap][race]") {
    const Fixture fx(TEST_THREADS_LIB_A);
    for (const auto family : {
             presets::ThreadControl::Openblas,
             presets::ThreadControl::Mkl,
             presets::ThreadControl::Openmp,
             presets::ThreadControl::Aocl,
             presets::ThreadControl::Accelerate,
         }) {
        auto& table = freshTable(provider(TEST_THREADS_LIB_A, family));
        std::atomic<bool> stop{false};
        std::atomic<int> calls{0};
        std::vector<std::thread> callers;
        callers.reserve(4);
        for (int i = 0; i < 4; ++i) {
            callers.emplace_back([&] {
                const std::array<double, 2> x{1.0, 2.0};
                while (!stop.load(std::memory_order_relaxed)) {
                    (void)cblas_ddot(2, x.data(), 1, x.data(), 1);
                    calls.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }
        // Start setting only once every caller is calling, so the race is real under any load.
        while (calls.load() < 4) {
            std::this_thread::yield();
        }
        for (int n = 1; n <= 200; ++n) {
            REQUIRE(blasius_set_num_threads(1 + (n % 7)) == BLASIUS_STATUS_OK);
            if (n % 50 == 0) { REQUIRE(table.loadProvider(provider(TEST_THREADS_LIB_A, family)).has_value()); }
            (void)blasius_get_num_threads();
        }
        stop.store(true);
        for (auto& t : callers) {
            t.join();
        }
        CHECK(calls.load() > 0);
        table.reset();
    }
}
