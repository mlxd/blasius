// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_sparse_swap.cpp
 * @brief Sparse Slots: Swap per width, per-matrix binding and fallback,
 *        independence from the dense Surface, and library sharing through the
 *        provider registry.
 *
 * Built as its own executable so the `tsan` preset can run it under
 * ThreadSanitizer (ctest -L swap).
 */
// NOLINTBEGIN(concurrency-mt-unsafe): the test sets and reads the process environment on the Catch2 thread, before the code under test reads it
#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "blasius/blasius.h"
#include "blasius/blasius_sparse.h"
#include "dispatch_table.hpp"
#include "sparse_slots.hpp"
#include "test_presets.hpp"

#ifdef __linux__
#include <link.h>
#endif

#ifndef SWAP_PROVIDER_A
#error "SWAP_PROVIDER_A must name a dense swap fixture library"
#endif

using namespace blasius;
using namespace blasius::sparse;
namespace cfg = blasius::config;

namespace {

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;

// 3x3, nnz = 5: [1 0 2; 0 3 0; 4 0 5]. With x = (1, 2, 3), the reference
// provider gives y = (7, 6, 19).
constexpr std::array<int, 4> kRowPtr{0, 2, 3, 5};
constexpr std::array<int, 5> kColInd{0, 2, 1, 0, 2};
constexpr std::array<std::int64_t, 4> kRowPtr64{0, 2, 3, 5};
constexpr std::array<std::int64_t, 5> kColInd64{0, 2, 1, 0, 2};
constexpr std::array<double, 5> kValues{1.0, 2.0, 3.0, 4.0, 5.0};
constexpr std::array<double, 3> kX{1.0, 2.0, 3.0};
constexpr std::array<double, 3> kReferenceY{7.0, 6.0, 19.0};

/**
 * @brief A fake Adapter whose spmv writes -tag to every row, so a result says which provider served
 *        it.
 *
 * Tag 0 is never used; the reference provider's results are all positive.
 */
class FakeAdapter final : public Adapter {
  public:
    FakeAdapter(int tag, bool declines_ilp64) : tag_(tag), declines_ilp64_(declines_ilp64), name_("fake_" + std::to_string(tag)) {}

    [[nodiscard]] const char* name() const override { return name_.c_str(); }
    Status createHandle(const MatrixView& mat, void** handle) override {
        *handle = nullptr;
        return declines_ilp64_ && mat.width == ILP64 ? Status::Unsupported : Status::Ok;
    }
    Status spmv(Op /*op*/, const void* /*alpha*/, const MatrixView& mat, void* /*handle*/, const void* /*x*/, const void* /*beta*/,
                void* y) override {
        for (long long i = 0; i < mat.rows; ++i) {
            static_cast<double*>(y)[i] = -static_cast<double>(tag_);
        }
        return Status::Ok;
    }
    Status spmm(Layout /*layout*/, Op /*op*/, const void* /*alpha*/, const MatrixView& /*mat*/, void* /*handle*/, const void* /*b*/,
                long long /*ncols_b*/, long long /*ldb*/, const void* /*beta*/, void* /*c*/, long long /*ldc*/) override {
        return Status::Unsupported;
    }

  private:
    int tag_;
    bool declines_ilp64_;
    std::string name_;
};

/** @brief The count the thread-recording fake last received, and how often. */
std::atomic<int> g_fake_threads{0};
std::atomic<int> g_fake_thread_calls{0};

/** @brief A fake Adapter that records the requested thread count it is given. */
class ThreadRecordingAdapter final : public Adapter {
  public:
    [[nodiscard]] const char* name() const override { return "fake_threads"; }
    void setNumThreads(int count) override {
        g_fake_threads.store(count);
        g_fake_thread_calls.fetch_add(1);
    }
    Status spmv(Op /*op*/, const void* /*alpha*/, const MatrixView& /*mat*/, void* /*handle*/, const void* /*x*/, const void* /*beta*/,
                void* /*y*/) override {
        return Status::Unsupported;
    }
    Status spmm(Layout /*layout*/, Op /*op*/, const void* /*alpha*/, const MatrixView& /*mat*/, void* /*handle*/, const void* /*b*/,
                long long /*ncols_b*/, long long /*ldb*/, const void* /*beta*/, void* /*c*/, long long /*ldc*/) override {
        return Status::Unsupported;
    }
};

/** @brief Adapter factory for the fake providers: needs no library. */
template <int Tag, bool DeclinesIlp64 = false>
std::unique_ptr<Adapter> createFake(providers::SharedLibrary* /*unused*/, cfg::IndexWidth /*unused*/) {
    return std::make_unique<FakeAdapter>(Tag, DeclinesIlp64);
}

/**
 * @brief An Adapter that needs the fixture library: it responds only when the library has the dense
 *        fixture's ddot entry point.
 */
std::unique_ptr<Adapter> createNeedingFixture(providers::SharedLibrary* lib, cfg::IndexWidth /*unused*/) {
    if (lib == nullptr || lib->symbol("fx_cblas_ddot") == nullptr) { return nullptr; }
    return std::make_unique<FakeAdapter>(9, false);
}

// NOLINTNEXTLINE(modernize-use-string-view): callers build std::strings from it
std::string fixtureLibrary(config::IndexWidth /*width*/) { return SWAP_PROVIDER_A; }

/**
 * @brief "fake_N" is provider N; "fake_lib" needs a library, "fake_unresponsive" opens one that
 *        never responds.
 */
void registerFakes(SparseSlots& slots) {
    REQUIRE(slots.registerAdapter("fake_1", {.create = &createFake<1>}).has_value());
    REQUIRE(slots.registerAdapter("fake_2", {.create = &createFake<2>}).has_value());
    REQUIRE(slots.registerAdapter("fake_3", {.create = &createFake<3, true>}).has_value());
    REQUIRE(slots
                .registerAdapter(
                    "fake_threads",
                    {.create = [](providers::SharedLibrary*,
                                  cfg::IndexWidth) { return std::unique_ptr<Adapter>{std::make_unique<ThreadRecordingAdapter>()}; }})
                .has_value());
    REQUIRE(slots.registerAdapter("fake_lib", {.default_library = &fixtureLibrary, .create = &createNeedingFixture}).has_value());
    REQUIRE(slots
                .registerAdapter("fake_unresponsive",
                                 {.default_library = &fixtureLibrary,
                                  .create = [](providers::SharedLibrary*, cfg::IndexWidth) { return std::unique_ptr<Adapter>{}; }})
                .has_value());
}

/**
 * @brief The process-wide tables, back to empty before and after each test case, with the fakes
 *        registered once.
 */
struct TablesGuard {
    TablesGuard() {
        static std::once_flag once;
        std::call_once(once, [] { registerFakes(SparseSlots::instance()); });
        reset();
    }
    ~TablesGuard() { reset(); }
    TablesGuard(const TablesGuard&) = delete;
    TablesGuard(TablesGuard&&) = delete;
    TablesGuard& operator=(const TablesGuard&) = delete;
    TablesGuard& operator=(TablesGuard&&) = delete;

    static void reset() {
        SparseSlots::instance().reset();
        DispatchTable::instance().reset();
    }
};

/** @brief A small test matrix at @p width through the public C API. */
blasius_sparse_mat* createMatrix(cfg::IndexWidth width) {
    blasius_sparse_mat* mat = nullptr;
    const auto st = width == ILP64 ? blasius_sparse_create_csr_d_64(&mat, 3, 3, 5, kRowPtr64.data(), kColInd64.data(), kValues.data())
                                   : blasius_sparse_create_csr_d(&mat, 3, 3, 5, kRowPtr.data(), kColInd.data(), kValues.data());
    REQUIRE(st == BLASIUS_SPARSE_OK);
    return mat;
}

/** @brief y = A x for the test matrix through the public C API; servedBy() tells from y which provider computed it. */
std::array<double, 3> multiply(const blasius_sparse_mat* mat) {
    std::array<double, 3> y{};
    REQUIRE(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, kX.data(), 0.0, y.data()) == BLASIUS_SPARSE_OK);
    return y;
}

/** @brief The provider @p mat is bound to. */
std::string providerOf(const blasius_sparse_mat* mat) { return blasius_sparse_matrix_provider_name(mat); }

/** @brief Which provider a result came from: -tag for fakes, positive for reference. */
std::string servedBy(const std::array<double, 3>& y) {
    if (y == kReferenceY) { return "reference"; }
    for (int tag : {1, 2, 3}) {
        if (y[0] == -tag) { return "fake_" + std::to_string(tag); }
    }
    return "unrecognised";
}

/** @brief A dense provider over the Swap fixture library at @p width (prefix `fx_`), for the library-sharing cases. */
cfg::ProviderConfig denseFixture(cfg::IndexWidth width) {
    return {.lib_path = SWAP_PROVIDER_A, .prefix = "fx_", .suffix = width == ILP64 ? "64_" : "", .index_width = width};
}

} // namespace

TEST_CASE("A Swap leaves an existing matrix on its provider and serves new ones from the new provider", "[swap][sparse]") {
    TablesGuard guard;
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(LP64, "fake_1").has_value());

    blasius_sparse_mat* old_mat = createMatrix(LP64);
    REQUIRE(providerOf(old_mat) == "fake_1");

    REQUIRE(slots.swap(LP64, "fake_2").has_value());
    REQUIRE(providerOf(old_mat) == "fake_1");
    REQUIRE(servedBy(multiply(old_mat)) == "fake_1");
    blasius_sparse_mat* new_mat = createMatrix(LP64);
    REQUIRE(providerOf(new_mat) == "fake_2");
    REQUIRE(servedBy(multiply(new_mat)) == "fake_2");

    // Swapping to the reference provider, and back to a retained one.
    REQUIRE(slots.swap(LP64, "reference").has_value());
    blasius_sparse_mat* ref_mat = createMatrix(LP64);
    REQUIRE(providerOf(ref_mat) == "reference");
    REQUIRE(multiply(ref_mat) == kReferenceY);
    REQUIRE(servedBy(multiply(old_mat)) == "fake_1");

    REQUIRE(blasius_sparse_destroy(old_mat) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(new_mat) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(ref_mat) == BLASIUS_SPARSE_OK);
}

TEST_CASE("One requested count covers the sparse Slots: at publish and at each set", "[swap][sparse][threads]") {
    TablesGuard guard;
    auto& slots = SparseSlots::instance();
    DispatchTable::instance().reset();
    g_fake_threads.store(0);
    g_fake_thread_calls.store(0);

    // Nothing requested: a publish calls no setter.
    REQUIRE(slots.swap(LP64, "fake_threads").has_value());
    CHECK(g_fake_thread_calls.load() == 0);

    // A set reaches the Active sparse provider.
    REQUIRE(blasius_set_num_threads(4) == BLASIUS_STATUS_OK);
    CHECK(g_fake_threads.load() == 4);

    // A provider published later takes the requested count.
    g_fake_threads.store(0);
    REQUIRE(slots.swap(LP64, "fake_1").has_value());
    REQUIRE(slots.swap(LP64, "fake_threads").has_value());
    CHECK(g_fake_threads.load() == 4);
    DispatchTable::instance().reset();
}

TEST_CASE("Sparse Swap while other threads multiply is clean", "[swap][sparse]") {
    TablesGuard guard;
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(LP64, "fake_1").has_value());
    // One handle per multiplying thread: a handle is used by one thread at a time.
    std::array<blasius_sparse_mat*, 3> pinned{};
    for (auto*& mat : pinned) {
        mat = createMatrix(LP64);
        REQUIRE(providerOf(mat) == "fake_1");
    }

    std::atomic<bool> stop{false};
    std::atomic<int> wrong{0};
    std::atomic<long> multiplies{0};
    std::vector<std::thread> workers;

    // Multipliers on the matrices created before any Swap: always their provider.
    for (const auto* mat : pinned) {
        // NOLINTNEXTLINE(performance-inefficient-vector-operation): a few test threads from several loops
        workers.emplace_back([&, mat] {
            std::array<double, 3> y{};
            while (!stop.load()) {
                if (blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, kX.data(), 0.0, y.data()) != BLASIUS_SPARSE_OK ||
                    servedBy(y) != "fake_1") {
                    wrong.fetch_add(1);
                }
                multiplies.fetch_add(1);
            }
        });
    }
    // Creators: whichever provider is Active, the matrix reports it and is
    // served by it.
    for (int i = 0; i < 2; ++i) {
        workers.emplace_back([&] {
            while (!stop.load()) {
                blasius_sparse_mat* mat = nullptr;
                if (blasius_sparse_create_csr_d(&mat, 3, 3, 5, kRowPtr.data(), kColInd.data(), kValues.data()) != BLASIUS_SPARSE_OK) {
                    wrong.fetch_add(1);
                    continue;
                }
                std::array<double, 3> y{};
                blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, kX.data(), 0.0, y.data());
                if (providerOf(mat) != servedBy(y)) { wrong.fetch_add(1); }
                blasius_sparse_destroy(mat);
            }
        });
    }

    constexpr std::array<const char*, 3> kNames{"fake_2", "reference", "fake_1"};
    // Keep Swapping until the workers are demonstrably running alongside.
    for (std::size_t i = 0; i < 300 || multiplies.load() < 1000; ++i) {
        REQUIRE(slots.swap(LP64, kNames[i % kNames.size()]).has_value());
        if (i % 16 == 0) { std::this_thread::yield(); }
    }
    // After the last Swap returns, new matrices see the new provider.
    REQUIRE(slots.swap(LP64, "fake_2").has_value());
    blasius_sparse_mat* after = createMatrix(LP64);
    REQUIRE(providerOf(after) == "fake_2");
    blasius_sparse_destroy(after);

    stop.store(true);
    for (auto& t : workers) {
        t.join();
    }
    REQUIRE(wrong.load() == 0);
    REQUIRE(multiplies.load() > 0);
    for (auto* mat : pinned) {
        REQUIRE(providerOf(mat) == "fake_1");
        blasius_sparse_destroy(mat);
    }
}

TEST_CASE("Dense Swap does not change the sparse provider, and the reverse", "[swap][sparse]") {
    TablesGuard guard;
    auto& sparse_slots = SparseSlots::instance();
    auto& dense = DispatchTable::instance();

    REQUIRE(sparse_slots.swap(LP64, "fake_1").has_value());
    const auto sparse_lp = sparse_slots.slotInfo(LP64);
    const auto sparse_ilp = sparse_slots.slotInfo(ILP64);

    REQUIRE(dense.swap(denseFixture(LP64)).has_value());
    REQUIRE(dense.swap(denseFixture(ILP64)).has_value());
    REQUIRE(sparse_slots.slotInfo(LP64).provider_name == sparse_lp.provider_name);
    REQUIRE(sparse_slots.slotInfo(LP64).swap_count == sparse_lp.swap_count);
    REQUIRE(sparse_slots.slotInfo(ILP64).swap_count == sparse_ilp.swap_count);
    REQUIRE(std::string_view{blasius_sparse_provider_name(BLASIUS_WIDTH_LP64)} == "fake_1");

    const auto dense_lp = dense.slotInfo(LP64);
    const auto dense_ilp = dense.slotInfo(ILP64);
    REQUIRE(sparse_slots.swap(ILP64, "fake_2").has_value());
    REQUIRE(sparse_slots.swap(LP64, "reference").has_value());
    REQUIRE(dense.slotInfo(LP64).swap_count == dense_lp.swap_count);
    REQUIRE(dense.slotInfo(ILP64).swap_count == dense_ilp.swap_count);
    REQUIRE(dense.slotInfo(LP64).library_path == dense_lp.library_path);
}

TEST_CASE("Swapping one sparse width never moves the other", "[swap][sparse]") {
    TablesGuard guard;
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(LP64, "fake_1").has_value());
    REQUIRE(slots.swap(ILP64, "fake_2").has_value());
    const auto ilp_swaps = slots.slotInfo(ILP64).swap_count;

    REQUIRE(slots.swap(LP64, "fake_2").has_value());
    REQUIRE(slots.slotInfo(ILP64).provider_name == "fake_2");
    REQUIRE(slots.slotInfo(ILP64).swap_count == ilp_swaps);
    REQUIRE(std::string_view{blasius_sparse_provider_name(BLASIUS_WIDTH_ILP64)} == "fake_2");

    blasius_sparse_mat* lp = createMatrix(LP64);
    blasius_sparse_mat* ilp = createMatrix(ILP64);
    REQUIRE(providerOf(lp) == "fake_2");
    REQUIRE(providerOf(ilp) == "fake_2");
    blasius_sparse_destroy(lp);
    blasius_sparse_destroy(ilp);
}

TEST_CASE("A failed sparse Swap keeps the old provider serving", "[swap][sparse]") {
    TablesGuard guard;
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(LP64, "fake_1").has_value());
    const auto swaps = slots.slotInfo(LP64).swap_count;

    SECTION("unknown provider") { REQUIRE(toStatus(slots.swap(LP64, "no_such_provider")) == Status::InvalidConfig); }
    SECTION("library that fails to open") {
        REQUIRE(toStatus(slots.swap(LP64, "fake_lib", "libblasius_no_such_provider.so")) == Status::LibraryNotFound);
    }
    SECTION("library that opens but whose Adapter does not respond") {
        REQUIRE(toStatus(slots.swap(LP64, "fake_unresponsive")) == Status::SymbolNotFound);
    }
    SECTION("MKL runtime that is not there") {
        REQUIRE(toStatus(slots.swap(LP64, "mkl", "libblasius_no_such_mkl.so")) == Status::LibraryNotFound);
    }

    REQUIRE(slots.slotInfo(LP64).provider_name == "fake_1");
    REQUIRE(slots.slotInfo(LP64).swap_count == swaps);
    blasius_sparse_mat* mat = createMatrix(LP64);
    REQUIRE(providerOf(mat) == "fake_1");
    blasius_sparse_destroy(mat);
}

TEST_CASE("A matrix the Active provider declines moves to the reference provider", "[swap][sparse]") {
    TablesGuard guard;
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(LP64, "fake_3").has_value());
    REQUIRE(slots.swap(ILP64, "fake_3").has_value());

    blasius_sparse_mat* lp = createMatrix(LP64);
    blasius_sparse_mat* ilp = createMatrix(ILP64);
    REQUIRE(providerOf(lp) == "fake_3");
    REQUIRE(providerOf(ilp) == "reference");
    REQUIRE(servedBy(multiply(lp)) == "fake_3");
    REQUIRE(multiply(ilp) == kReferenceY);

    // The Slot still reports the Active provider; only the matrix fell back.
    REQUIRE(slots.slotInfo(ILP64).provider_name == "fake_3");
    REQUIRE(std::string_view{blasius_sparse_provider_name(BLASIUS_WIDTH_ILP64)} == "fake_3");

    blasius_sparse_destroy(lp);
    blasius_sparse_destroy(ilp);
}

TEST_CASE("Sparse Slot introspection reports provider, library and Backend per width", "[swap][sparse]") {
    TablesGuard guard;
    auto& slots = SparseSlots::instance();

    REQUIRE_FALSE(slots.slotInfo(LP64).active);
    const auto before = slots.slotInfo(LP64).swap_count;
    REQUIRE(slots.swap(LP64, "fake_lib").has_value());
    REQUIRE(slots.swap(ILP64, "fake_1").has_value());

    const auto lp = slots.slotInfo(LP64);
    REQUIRE(lp.active);
    REQUIRE(lp.provider_name == "fake_lib");
    REQUIRE(lp.library_path == SWAP_PROVIDER_A);
    REQUIRE(lp.backend == BLASIUS_BACKEND_CPU);
    REQUIRE(lp.swap_count == before + 1);

    const auto ilp = slots.slotInfo(ILP64);
    REQUIRE(ilp.provider_name == "fake_1");
    REQUIRE(ilp.library_path.empty());
    REQUIRE(ilp.backend == BLASIUS_BACKEND_CPU);

    // The reference provider is a provider too.
    REQUIRE(slots.swap(LP64, "reference").has_value());
    REQUIRE(slots.slotInfo(LP64).provider_name == "reference");
    REQUIRE(slots.slotInfo(LP64).backend == BLASIUS_BACKEND_CPU);
    REQUIRE(slots.slotInfo(LP64).swap_count == before + 2);
}

TEST_CASE("Dense and sparse that select one library share one loaded instance", "[swap][sparse]") {
    TablesGuard guard;
    auto& slots = SparseSlots::instance();
    auto& dense = DispatchTable::instance();

    REQUIRE(dense.swap(denseFixture(LP64)).has_value());
    const auto opened = providers::openedLibraryCount();
    REQUIRE(slots.swap(LP64, "fake_lib").has_value());
    REQUIRE(slots.swap(ILP64, "fake_lib").has_value());
    REQUIRE(dense.swap(denseFixture(ILP64)).has_value());
    REQUIRE(providers::openedLibraryCount() == opened);

#ifdef __linux__
    // One mapping of the library in the process, however many Slots hold it.
    struct Scan {
        std::string leaf;
        int mappings{0};
    } scan{.leaf = std::string{SWAP_PROVIDER_A}.substr(std::string{SWAP_PROVIDER_A}.find_last_of('/') + 1), .mappings = 0};
    dl_iterate_phdr(
        [](dl_phdr_info* info, std::size_t, void* data) {
            auto& s = *static_cast<Scan*>(data);
            const std::string_view name{info->dlpi_name};
            if (name.size() >= s.leaf.size() && name.substr(name.size() - s.leaf.size()) == s.leaf) { ++s.mappings; }
            return 0;
        },
        &scan);
    REQUIRE(scan.mappings == 1);
#endif
}

#ifdef __linux__
TEST_CASE("MKL selected for both Surfaces shares one libmkl_rt (opt-in)", "[swap][sparse][system]") {
    TablesGuard guard;
    const char* env = std::getenv("BLASIUS_TEST_MKL_LIB");
    const std::string lib = env != nullptr ? env : "libmkl_rt.so";
    auto& slots = SparseSlots::instance();
    auto& dense = DispatchTable::instance();

    auto mkl = blasius::test::presetConfig("mkl", LP64, lib);
    if (!dense.swap(mkl).has_value() || !slots.swap(LP64, "mkl", lib).has_value()) { SKIP("MKL runtime not available"); }
    REQUIRE(slots.slotInfo(LP64).provider_name == "mkl");

    // One libmkl_rt serves both widths, side by side.
    REQUIRE(slots.swap(ILP64, "mkl", lib).has_value());
    blasius_sparse_mat* lp = createMatrix(LP64);
    blasius_sparse_mat* ilp = createMatrix(ILP64);
    REQUIRE(providerOf(lp) == "mkl");
    REQUIRE(providerOf(ilp) == "mkl");
    REQUIRE(multiply(lp) == kReferenceY);
    REQUIRE(multiply(ilp) == kReferenceY);
    blasius_sparse_destroy(lp);
    blasius_sparse_destroy(ilp);

    struct Scan {
        int mappings{0};
    } scan;
    dl_iterate_phdr(
        [](dl_phdr_info* info, std::size_t, void* data) {
            if (std::strstr(info->dlpi_name, "libmkl_rt") != nullptr) { ++static_cast<Scan*>(data)->mappings; }
            return 0;
        },
        &scan);
    REQUIRE(scan.mappings == 1);
}
#endif

namespace {
std::atomic<int> g_hook_runs{0};
std::atomic<bool> g_hook_fail{false};

/** @brief A prepare step that counts its runs, and fails when the library did not open or g_hook_fail is set. */
expected<void, Status> countingHook(sparse::detail::PrepareContext& ctx) {
    // Runs after open and before check_responds: the library is open, nothing
    // is published yet.
    g_hook_runs.fetch_add(1);
    if (!ctx.incoming.library_path.empty() && ctx.incoming.library == nullptr) { return unexpected{Status::ProviderFailure}; }
    if (g_hook_fail.load()) { return unexpected{Status::ProviderFailure}; }
    return {};
}
} // namespace

TEST_CASE("Sparse prepare steps run in order, accept inserted steps and run once per provider", "[swap][sparse]") {
    SparseSlots slots;
    registerFakes(slots);

    REQUIRE(slots.prepareSteps() == std::vector<std::string_view>{"open", "check_responds"});
    REQUIRE(toStatus(slots.insertPrepareStep("no_such_step", {.name = "hook", .run = &countingHook})) == Status::InvalidConfig);
    REQUIRE(slots.insertPrepareStep("open", {.name = "hook", .run = &countingHook}).has_value());
    REQUIRE(slots.prepareSteps() == std::vector<std::string_view>{"open", "hook", "check_responds"});

    g_hook_runs.store(0);
    g_hook_fail.store(false);
    REQUIRE(slots.swap(LP64, "fake_lib").has_value());
    REQUIRE(g_hook_runs.load() == 1);
    REQUIRE(slots.swap(LP64, "fake_1").has_value());
    REQUIRE(g_hook_runs.load() == 2);
    // Swap back to a retained provider: nothing to prepare again.
    REQUIRE(slots.swap(LP64, "fake_lib").has_value());
    REQUIRE(g_hook_runs.load() == 2);
    REQUIRE(slots.slotInfo(LP64).provider_name == "fake_lib");

    g_hook_fail.store(true);
    REQUIRE(toStatus(slots.swap(LP64, "fake_2")) == Status::ProviderFailure);
    REQUIRE(slots.slotInfo(LP64).provider_name == "fake_lib");
    g_hook_fail.store(false);
}

namespace {

/** @brief Resolver options over a fixed fake environment. */
cfg::resolver_options fakeEnv(std::vector<std::pair<std::string, std::string>> vars) {
    auto env = std::make_shared<std::vector<std::pair<std::string, std::string>>>(std::move(vars));
    cfg::resolver_options o;
    o.getenv_fn = [env](const char* name) -> const char* {
        for (const auto& [k, v] : *env) {
            if (k == name) { return v.c_str(); }
        }
        return nullptr;
    };
    o.read_file = [](const std::string&, std::string&) { return false; };
    o.library_dir = [] { return std::string{}; };
    return o;
}

} // namespace

TEST_CASE("The sparse Slot resolves its provider through the configuration", "[sparse][config]") {
    SECTION("a provider word selects the Adapter registered under it") {
        SparseSlots slots{
            fakeEnv({{"BLASIUS_SPARSE_ILP64_PROVIDER", "fake_2"}}
            )
        };
        registerFakes(slots);
        REQUIRE(slots.active(LP64)->name == "reference");
        REQUIRE(slots.active(ILP64)->name == "fake_2");
        const auto v = slots.resolver().view(cfg::surface::sparse, cfg::width::ilp64);
        REQUIRE(v.provider.prov.src == cfg::source::env);
    }

    SECTION("the deprecated BLASIUS_SPARSE_BACKEND still works, end to end") {
        SparseSlots slots{
            fakeEnv({{"BLASIUS_SPARSE_BACKEND", "fake_1"}}
            )
        };
        registerFakes(slots);
        REQUIRE(slots.active(LP64)->name == "fake_1");
    }

    SECTION("a path is offered to the registered Adapters in order") {
        SparseSlots slots{
            fakeEnv({{"BLASIUS_SPARSE_LP64_PROVIDER", SWAP_PROVIDER_A}}
            )
        };
        REQUIRE(slots.registerAdapter("fake_lib", {.create = &createNeedingFixture}).has_value());
        const auto& e = *slots.active(LP64);
        REQUIRE(e.name == "fake_lib");
        REQUIRE(e.library_path == SWAP_PROVIDER_A);
    }

    SECTION("an unusable provider falls back to the reference provider") {
        SparseSlots slots{
            fakeEnv({{"BLASIUS_SPARSE_PROVIDER", "no_such_adapter"}}
            )
        };
        REQUIRE(slots.active(LP64)->name == "reference");
    }

    SECTION("a programmatic Swap records Application provenance and resolves the Slot") {
        SparseSlots slots{fakeEnv({})};
        registerFakes(slots);
        const cfg::caller_info who{.object = "/usr/bin/app", .file = {}};
        REQUIRE(slots.swap(LP64, "fake_2", {}, who).has_value());
        const auto v = slots.resolver().view(cfg::surface::sparse, cfg::width::lp64);
        REQUIRE(v.resolved);
        REQUIRE(v.provider.prov.src == cfg::source::application);
        REQUIRE(v.provider.prov.caller == who);
    }
}

TEST_CASE("The sparse Slot selects its default lazily and independently per width", "[sparse]") {
    SparseSlots slots;
    REQUIRE_FALSE(slots.slotInfo(LP64).active);
    REQUIRE(slots.active(LP64)->name == "reference");
    REQUIRE(slots.slotInfo(LP64).active);
    REQUIRE_FALSE(slots.slotInfo(ILP64).active);
    REQUIRE(slots.baseline(ILP64).name == "reference");
    REQUIRE(slots.baseline(ILP64).width == ILP64);
    // The resolver reports the Baseline provider that serves.
    REQUIRE(slots.resolver().view(cfg::surface::sparse, cfg::width::lp64).baseline.stated.name == slots.baseline(LP64).name);
    REQUIRE(slots.resolver().view(cfg::surface::sparse, cfg::width::ilp64).baseline.stated.name == slots.baseline(ILP64).name);
}

TEST_CASE("sparse.baseline serves the matrices the Active provider declines", "[sparse][config]") {
    SECTION("an env baseline is where a declined matrix goes, with its provenance") {
        // fake_3 declines ILP64 matrices; fake_1 is the configured Baseline provider.
        SparseSlots slots{
            fakeEnv({{"BLASIUS_SPARSE_ILP64_PROVIDER", "fake_3"}, {"BLASIUS_SPARSE_ILP64_BASELINE", "fake_1"}}
            )
        };
        registerFakes(slots);
        REQUIRE(slots.active(ILP64)->name == "fake_3");
        const auto& b = slots.baseline(ILP64);
        REQUIRE(b.name == "fake_1");
        REQUIRE(slots.baseline(LP64).name == "reference"); // the other width states none
        const auto v = slots.resolver().view(cfg::surface::sparse, cfg::width::ilp64);
        REQUIRE(v.baseline.prov.src == cfg::source::env);

        // The matrix's own path: Active declines, the Baseline provider takes it.
        const std::vector<std::int64_t> rp{0, 1};
        const std::vector<std::int64_t> ci{0};
        const std::vector<double> val{1.0};
        const MatrixView mat{
            .rows = 1,
            .cols = 1,
            .nnz = 1,
            .offsets = rp.data(),
            .indices = ci.data(),
            .values = val.data(),
            .width = ILP64,
            .index_width = ILP64,
        };
        void* h = nullptr;
        REQUIRE_FALSE(ok(slots.active(ILP64)->adapter->createHandle(mat, &h)));
        REQUIRE(ok(b.adapter->createHandle(mat, &h)));
    }

    SECTION("a config file baseline carries file provenance") {
        SparseSlots slots{fakeEnv({})};
        registerFakes(slots);
        REQUIRE(slots.resolver().set_config_text("sparse.lp64.baseline = \"fake_2\"\n").has_value());
        REQUIRE(slots.baseline(LP64).name == "fake_2");
        REQUIRE(slots.resolver().view(cfg::surface::sparse, cfg::width::lp64).baseline.prov.src == cfg::source::file);
        REQUIRE(slots.baseline(ILP64).name == "reference");
    }

    SECTION("an unloadable baseline warns and the reference provider serves") {
        SparseSlots slots{
            fakeEnv({{"BLASIUS_SPARSE_LP64_BASELINE", "no_such_adapter"}}
            )
        };
        registerFakes(slots);
        REQUIRE(slots.baseline(LP64).name == "reference");

        SparseSlots unresponsive{
            fakeEnv({{"BLASIUS_SPARSE_LP64_BASELINE", "fake_unresponsive"}}
            )
        };
        registerFakes(unresponsive);
        REQUIRE(unresponsive.baseline(LP64).name == "reference");
    }

    SECTION("the baseline is independent of the Active provider") {
        SparseSlots slots{
            fakeEnv({{"BLASIUS_SPARSE_LP64_BASELINE", "fake_1"}}
            )
        };
        registerFakes(slots);
        REQUIRE(slots.swap(LP64, "fake_2").has_value());
        REQUIRE(slots.baseline(LP64).name == "fake_1");
        REQUIRE(slots.active(LP64)->name == "fake_2");
    }
}
// NOLINTEND(concurrency-mt-unsafe)
