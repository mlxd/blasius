// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_sparse_alloc.cpp
 * @brief Allocation failure in the sparse C API: every one becomes a status, no exception crosses
 *        the C ABI, and nothing leaks (ADR 0005).
 *
 * The executable replaces the global `operator new`, for libstdc++ and BLASius alike, with one
 * that can be told to fail its n-th allocation on the calling thread. A case repeats a call with
 * n = 1, 2, ... until it succeeds, so every allocation on the way fails once.
 */
#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <stdexcept>
#include <string_view>

#include "blasius/blasius_sparse.h"
#include "sparse_slots.hpp"

namespace {

/** @brief Allocations left on this thread before one fails; 0 fails none. */
thread_local int t_fail_in = 0;
/** @brief Blocks allocated and not yet freed, over the process. */
std::atomic<long> g_live{0};

/** @brief malloc with the live count; null when there is no memory. */
void* allocateNow(std::size_t size) noexcept {
    void* p = std::malloc(size == 0 ? 1 : size); // NOLINT(cppcoreguidelines-no-malloc): this is operator new
    if (p != nullptr) { g_live.fetch_add(1); }
    return p;
}

/** @brief allocateNow() with the injected failure. */
void* allocate(std::size_t size) {
    if (t_fail_in > 0) {
        --t_fail_in;
        if (t_fail_in == 0) { throw std::bad_alloc(); }
    }
    void* p = allocateNow(size);
    if (p == nullptr) { throw std::bad_alloc(); }
    return p;
}

/** @brief free with the live count. */
void release(void* p) noexcept {
    if (p == nullptr) { return; }
    g_live.fetch_sub(1);
    std::free(p); // NOLINT(cppcoreguidelines-no-malloc): this is operator delete
}

} // namespace

void* operator new(std::size_t size) { return allocate(size); }
void* operator new[](std::size_t size) { return allocate(size); }
// The sorts of libstdc++ ask for a buffer with these and do without when there is none, so they never
// fail here. A sanitizer's own ones would not match the operator delete below.
void* operator new(std::size_t size, const std::nothrow_t& /*tag*/) noexcept { return allocateNow(size); }
void* operator new[](std::size_t size, const std::nothrow_t& /*tag*/) noexcept { return allocateNow(size); }
void operator delete(void* p) noexcept { release(p); }
void operator delete[](void* p) noexcept { release(p); }
void operator delete(void* p, std::size_t /*size*/) noexcept { release(p); }
void operator delete[](void* p, std::size_t /*size*/) noexcept { release(p); }

using namespace blasius;
using namespace blasius::sparse;

namespace {

constexpr auto LP64 = config::IndexWidth::LP64;

constexpr std::array<int, 4> kRowPtr{0, 2, 3, 5};
constexpr std::array<int, 5> kColInd{0, 2, 1, 0, 2};
constexpr std::array<double, 5> kValues{1.0, 2.0, 3.0, 4.0, 5.0};

/** @brief blasius_sparse_create_csr_d on the test matrix. */
blasius_sparse_status create(blasius_sparse_mat** mat) {
    return blasius_sparse_create_csr_d(mat, 3, 3, 5, kRowPtr.data(), kColInd.data(), kValues.data());
}

/** @brief The test matrix's lower triangle, as COO so that a solve needs memory. */
blasius_sparse_status createLower(blasius_sparse_mat** mat) {
    static constexpr std::array<int, 5> row{0, 0, 1, 2, 2};
    blasius_sparse_desc d{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
    d.format = BLASIUS_SPARSE_FORMAT_COO;
    d.dtype = BLASIUS_SPARSE_DTYPE_D;
    d.kind = BLASIUS_SPARSE_KIND_TRIANGULAR;
    d.fill = BLASIUS_SPARSE_FILL_LOWER;
    d.rows = d.cols = 3;
    d.nnz = 5;
    d.offsets = row.data();
    d.indices = kColInd.data();
    d.values = kValues.data();
    return blasius_sparse_create(mat, &d);
}

/** @brief Run @p call with its @p n-th allocation failing. */
template <class F>
auto failingAt(int n, F&& call) {
    t_fail_in = n;
    auto result = call();
    t_fail_in = 0;
    return result;
}

/** @brief Create a matrix, failing each allocation on the way once. @return How many failed. */
int createThroughFailures() {
    for (int n = 1;; ++n) {
        // A failed create must clear the caller's pointer, whatever it held.
        auto* mat = reinterpret_cast<blasius_sparse_mat*>(&t_fail_in); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): never read
        const auto st = failingAt(n, [&] { return create(&mat); });
        if (st == BLASIUS_SPARSE_OK) {
            REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
            return n - 1;
        }
        REQUIRE(st == BLASIUS_SPARSE_ALLOC_FAILED);
        REQUIRE(mat == nullptr);
    }
}

/** @brief What a ThrowingAdapter does in each operation. */
enum class Throws : std::uint8_t { badAlloc, runtimeError };

/** @brief An Adapter that throws from every operation. */
template <Throws What>
class ThrowingAdapter final : public Adapter {
  public:
    [[nodiscard]] const char* name() const override { return "throwing"; }
    Status createHandle(const MatrixView& /*mat*/, void** /*handle*/) override {
        if (throws_on_create) { fail(); }
        return Status::Ok;
    }
    Status spmv(Op /*op*/, const void* /*alpha*/, const MatrixView& /*mat*/, void* /*handle*/, const void* /*x*/, const void* /*beta*/,
                void* /*y*/) override {
        fail();
    }
    Status spmm(Layout /*layout*/, Op /*op*/, const void* /*alpha*/, const MatrixView& /*mat*/, void* /*handle*/, const void* /*b*/,
                long long /*ncols_b*/, long long /*ldb*/, const void* /*beta*/, void* /*c*/, long long /*ldc*/) override {
        fail();
    }
    Status trsv(Op /*op*/, const void* /*alpha*/, const MatrixView& /*mat*/, void* /*handle*/, const void* /*b*/, void* /*x*/) override {
        fail();
    }
    Status toCsr(Op /*op*/, const MatrixView& /*mat*/, void* /*handle*/, const std::function<void(const MatrixView&)>& /*use*/) override {
        fail();
    }

    Status spgemm(Op /*op_a*/, const Operand& /*a*/, Op /*op_b*/, const Operand& /*b*/,
                  const std::function<void(const MatrixView&)>& /*use*/) override {
        fail();
    }
    Status add(Op /*op*/, const void* /*alpha*/, const Operand& /*a*/, const Operand& /*b*/,
               const std::function<void(const MatrixView&)>& /*use*/) override {
        fail();
    }

    static inline bool throws_on_create = true;

  private:
    [[noreturn]] static void fail() {
        if constexpr (What == Throws::badAlloc) {
            throw std::bad_alloc();
        } else {
            throw std::runtime_error("adapter failure");
        }
    }
};

/** @brief Factory of a ThrowingAdapter. */
template <Throws What>
std::unique_ptr<Adapter> createThrowing(providers::SharedLibrary* /*lib*/, config::IndexWidth /*width*/) {
    return std::make_unique<ThrowingAdapter<What>>();
}

/** @brief Every operation on a ThrowingAdapter returns @p want. */
template <Throws What>
void checkThrowing(std::string_view name, blasius_sparse_status want) {
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.registerAdapter(name, {.create = &createThrowing<What>}).has_value());
    REQUIRE(slots.swap(LP64, name).has_value());

    ThrowingAdapter<What>::throws_on_create = true;
    blasius_sparse_mat* mat = nullptr;
    REQUIRE(create(&mat) == want);
    REQUIRE(mat == nullptr);

    ThrowingAdapter<What>::throws_on_create = false;
    REQUIRE(create(&mat) == BLASIUS_SPARSE_OK);
    const std::array<double, 3> x{1.0, 2.0, 3.0};
    std::array<double, 3> y{};
    CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, x.data(), 0.0, y.data()) == want);
    CHECK(blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, mat, x.data(), 1, 1, 0.0, y.data(), 1) == want);
    blasius_sparse_plan* plan = nullptr;
    blasius_int64 nnz = 0;
    CHECK(blasius_sparse_convert_plan(&plan, BLASIUS_SPARSE_NO_TRANS, mat, BLASIUS_SPARSE_FORMAT_CSC, &nnz) == want);
    CHECK(plan == nullptr);
    CHECK(blasius_sparse_spgemm_plan(&plan, BLASIUS_SPARSE_NO_TRANS, mat, BLASIUS_SPARSE_NO_TRANS, mat, &nnz) == want);
    CHECK(blasius_sparse_add_plan_d(&plan, BLASIUS_SPARSE_NO_TRANS, 1.0, mat, mat, &nnz) == want);
    CHECK(plan == nullptr);
    ThrowingAdapter<What>::throws_on_create = true;
    CHECK(blasius_sparse_values_changed(mat) == want);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);

    ThrowingAdapter<What>::throws_on_create = false;
    REQUIRE(createLower(&mat) == BLASIUS_SPARSE_OK);
    CHECK(blasius_sparse_trsv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, x.data(), y.data()) == want);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    REQUIRE(slots.swap(LP64, "reference").has_value());
}

} // namespace

// First in the file: only the first use of the sparse Surface builds the Slots
// and resolves the configuration, and each case is its own process under CTest.
TEST_CASE("Out of memory during the first use of the sparse Surface is a status", "[sparse][alloc]") {
    SECTION("through create") {
        CHECK(createThroughFailures() > 1);
        CHECK(std::string_view{blasius_sparse_provider_name(BLASIUS_WIDTH_LP64)} == "reference");
    }
    SECTION("through the provider name") {
        const char* name = nullptr;
        for (int n = 1; name == nullptr; ++n) {
            REQUIRE(n < 100000);
            name = failingAt(n, [] { return blasius_sparse_provider_name(BLASIUS_WIDTH_ILP64); });
        }
        CHECK(std::string_view{name} == "reference");
    }
}

TEST_CASE("A create that runs out of memory leaks nothing", "[sparse][alloc]") {
    REQUIRE(createThroughFailures() >= 1); // the first use's own allocations stay
    const long before = g_live.load();
    const int failures = createThroughFailures();
    const long after = g_live.load();
    CHECK(failures == 1); // the handle itself
    CHECK(after == before);
}

TEST_CASE("Solves and conversions that run out of memory write nothing and leak nothing", "[sparse][alloc]") {
    blasius_sparse_mat* mat = nullptr;
    REQUIRE(createLower(&mat) == BLASIUS_SPARSE_OK);
    const std::array<double, 3> b{1.0, 2.0, 3.0};
    std::array<double, 3> x{};
    blasius_sparse_plan* plan = nullptr;
    blasius_int64 nnz = 0;
    std::array<int, 4> col_ptr{};
    std::array<int, 5> row_ind{};
    std::array<double, 5> values{};
    const auto solve = [&] { return blasius_sparse_trsv_d(BLASIUS_SPARSE_TRANS, 1.0, mat, b.data(), x.data()); };
    const auto convert = [&] { return blasius_sparse_convert_plan(&plan, BLASIUS_SPARSE_NO_TRANS, mat, BLASIUS_SPARSE_FORMAT_CSC, &nnz); };
    const auto fill = [&] { return blasius_sparse_plan_fill(plan, col_ptr.data(), row_ind.data(), values.data()); };
    const auto failures = [&](const auto& call, const auto& untouched) {
        for (int n = 1;; ++n) {
            const long before = g_live.load();
            if (failingAt(n, call) == BLASIUS_SPARSE_OK) { return n - 1; }
            REQUIRE(g_live.load() == before);
            REQUIRE(untouched());
        }
    };
    CHECK(failures(solve, [&] { return x == std::array<double, 3>{}; }) > 1);
    CHECK(failures(convert, [&] { return plan == nullptr && nnz == 0; }) > 1);
    CHECK(nnz == 4);                                  // the entry above the diagonal is not in the triangle
    CHECK(failures(fill, [] { return false; }) == 0); // the plan holds what it writes
    // New values: a fill that fails keeps the plan, and the next one works.
    values.fill(0.0);
    REQUIRE(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
    CHECK(failures(fill, [&] { return values == std::array<double, 5>{}; }) > 1);
    CHECK(values == std::array{1.0, 4.0, 3.0, 5.0, 0.0});
    REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

TEST_CASE("Products, sums and blocks that run out of memory write nothing and leak nothing", "[sparse][alloc]") {
    blasius_sparse_mat* a = nullptr;
    blasius_sparse_mat* b = nullptr;
    REQUIRE(create(&a) == BLASIUS_SPARSE_OK);
    REQUIRE(createLower(&b) == BLASIUS_SPARSE_OK);
    blasius_sparse_plan* plan = nullptr;
    blasius_int64 nnz = 0;
    const auto check = [&](const auto& make) {
        const auto failures = [](const auto& call, const auto& untouched) {
            for (int n = 1;; ++n) {
                const long before = g_live.load();
                if (failingAt(n, call) == BLASIUS_SPARSE_OK) { return n - 1; }
                REQUIRE(g_live.load() == before);
                REQUIRE(untouched());
            }
        };
        nnz = 0;
        const long before = g_live.load();
        CHECK(failures(make, [&] { return plan == nullptr && nnz == 0; }) > 1);
        REQUIRE((nnz > 0 && nnz <= 9));
        std::array<int, 4> offsets{};
        std::array<int, 9> indices{};
        std::array<double, 9> values{};
        const auto fill = [&] { return blasius_sparse_plan_fill(plan, offsets.data(), indices.data(), values.data()); };
        CHECK(failures(fill, [] { return false; }) == 0);
        values.fill(0.0);
        REQUIRE(blasius_sparse_values_changed(b) == BLASIUS_SPARSE_OK); // the second operand's
        CHECK(failures(fill, [&] { return values == std::array<double, 9>{}; }) > 1);
        CHECK(values[0] != 0.0);
        REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
        CHECK(g_live.load() == before);
    };
    check([&] { return blasius_sparse_spgemm_plan(&plan, BLASIUS_SPARSE_TRANS, a, BLASIUS_SPARSE_NO_TRANS, b, &nnz); });
    check([&] { return blasius_sparse_add_plan_d(&plan, BLASIUS_SPARSE_TRANS, 2.0, a, b, &nnz); });
    check([&] { return blasius_sparse_convert_bsr_plan(&plan, BLASIUS_SPARSE_TRANS, b, 3, 1, BLASIUS_SPARSE_ROW_MAJOR, &nnz); });
    REQUIRE(blasius_sparse_destroy(a) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(b) == BLASIUS_SPARSE_OK);
}

TEST_CASE("An exception in an Adapter is a status", "[sparse][alloc]") {
    SECTION("out of memory") { checkThrowing<Throws::badAlloc>("throws_bad_alloc", BLASIUS_SPARSE_ALLOC_FAILED); }
    SECTION("anything else") { checkThrowing<Throws::runtimeError>("throws_runtime_error", BLASIUS_SPARSE_PROVIDER_FAILURE); }
}

TEST_CASE("The out-of-memory status has a name", "[sparse][alloc]") {
    CHECK(static_cast<int>(BLASIUS_SPARSE_ALLOC_FAILED) == 4);
    CHECK(std::string_view{blasius_sparse_status_string(BLASIUS_SPARSE_ALLOC_FAILED)} == "out of memory");
}
