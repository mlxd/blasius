// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_sparse_products.cpp
 * @brief Products and sums of two sparse matrices on the reference provider: right against a dense
 *        oracle, in order, and refused when the offsets can't count the result.
 */
#include "test_sparse_products.hpp"

#include <array>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <numeric>
#include <string_view>
#include <vector>

#include "blasius/blasius_sparse.h"
#include "sparse_adapter.hpp"
#include "sparse_products.hpp"
#include "sparse_slots.hpp"
#include "test_sparse_stored.hpp"
#include "test_sparse_support.hpp"

using namespace sparse_test;

namespace {

constexpr auto kNoTrans = BLASIUS_SPARSE_NO_TRANS;
constexpr auto kTrans = BLASIUS_SPARSE_TRANS;

/** @brief Every pair of storages and attributes with these types. */
template <class T, class Offset, class Index>
void checkPairs() {
    for (const auto& [ta, tb] : pairsOf(everyMatrix(true))) {
        CAPTURE(ta.text(), tb.text());
        const auto by_reference = [](const PairCall& /*call*/, const auto* a, const auto* b) {
            CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(a)} == "reference");
            CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(b)} == "reference");
        };
        CHECK(pairOutputs<Stored<T, Offset, Index>>(ta, tb, by_reference).error() < kTolerance<T>);
    }
}

/** @brief A matrix over arrays that the caller keeps; its descriptor is zero but for these. */
struct Arrays {
    std::vector<int> offsets;
    std::vector<int> indices;
    std::vector<double> values;

    [[nodiscard]] blasius_sparse_mat* csr(int rows, int cols) const {
        blasius_sparse_mat* mat = nullptr;
        REQUIRE(blasius_sparse_create_csr_d(&mat, rows, cols, static_cast<int>(indices.size()), offsets.data(), indices.data(),
                                            values.data()) == BLASIUS_SPARSE_OK);
        return mat;
    }
};

/** @brief 0, 1, ... @p n - 1. */
std::vector<int> counted(int n) {
    std::vector<int> v(static_cast<std::size_t>(n));
    std::iota(v.begin(), v.end(), 0); // NOLINT(modernize-use-ranges): std::ranges::iota is C++23
    return v;
}

/** @brief The view the providers get of @p d. */
sparse::MatrixView viewOf(const blasius_sparse_desc& d) {
    return {
        .rows = d.rows,
        .cols = d.cols,
        .nnz = d.nnz,
        .offsets = d.offsets,
        .indices = d.indices,
        .values = d.values,
        .dtype = d.dtype,
        .width = LP64,
        .index_width = LP64,
        .format = d.format,
        .base = d.index_base,
        .kind = d.kind,
        .fill = d.fill,
        .diag = d.diag,
        .block_rows = d.format == BLASIUS_SPARSE_FORMAT_BSR ? d.block_rows : 1,
        .block_cols = d.format == BLASIUS_SPARSE_FORMAT_BSR ? d.block_cols : 1,
        .block_layout = d.format == BLASIUS_SPARSE_FORMAT_BSR ? d.block_layout : BLASIUS_SPARSE_ROW_MAJOR,
    };
}

/** @brief A provider that leaves zeros out of a product, so that the result's structure follows the values. */
class DroppingAdapter final : public sparse::Adapter {
  public:
    [[nodiscard]] const char* name() const override { return "dropping"; }
    blasius::Status createHandle(const sparse::MatrixView& /*mat*/, void** /*handle*/) override { return blasius::Status::Ok; }
    blasius::Status spmv(sparse::Op /*op*/, const void* /*alpha*/, const sparse::MatrixView& /*mat*/, void* /*handle*/, const void* /*x*/,
                         const void* /*beta*/, void* /*y*/) override {
        return blasius::Status::Unsupported;
    }
    blasius::Status spmm(sparse::Layout /*layout*/, sparse::Op /*op*/, const void* /*alpha*/, const sparse::MatrixView& /*mat*/,
                         void* /*handle*/, const void* /*b*/, long long /*ncols_b*/, long long /*ldb*/, const void* /*beta*/, void* /*c*/,
                         long long /*ldc*/) override {
        return blasius::Status::Unsupported;
    }
    blasius::Status spgemm(sparse::Op op_a, const sparse::Operand& a, sparse::Op op_b, const sparse::Operand& b,
                           const std::function<void(const sparse::MatrixView&)>& use) override {
        return sparse::referenceProvider().spgemm(op_a, a, op_b, b, [&](sparse::MatrixView made) {
            const std::array<std::int64_t, 2> none{0, 0};
            if (*static_cast<const double*>(made.values) == 0.0) {
                made.nnz = 0;
                made.offsets = none.data();
            }
            use(made);
        });
    }
};

} // namespace

TEMPLATE_TEST_CASE("Sparse products and sums agree with a dense oracle", "[sparse][correctness][spgemm]", float, double, C, Z) {
    SECTION("LP64") { checkPairs<TestType, int, int>(); }
    SECTION("ILP64") { checkPairs<TestType, blasius_int64, blasius_int64>(); }
    SECTION("64-bit offsets with 32-bit indices") { checkPairs<TestType, blasius_int64, int>(); }
}

TEST_CASE("A matrix can be multiplied by itself and added to itself", "[sparse][spgemm]") {
    Stored<double, int> a(9, 9, 4, {});
    auto* mat = a.create();
    blasius_sparse_plan* plan = nullptr;
    blasius_int64 nnz = 0;
    REQUIRE(blasius_sparse_spgemm_plan(&plan, kNoTrans, mat, kTrans, mat, &nnz) == BLASIUS_SPARSE_OK);
    const auto fill = [&] { return filled<decltype(a)>(plan, nnz, 9, BLASIUS_SPARSE_FORMAT_CSR); };
    const auto product = [&] { return multiplied(a.dense(kNoTrans), a.dense(kTrans), 9, 9, 9); };
    const auto pattern = multiplied(a.pattern(kNoTrans), a.pattern(kTrans), 9, 9, 9);
    CHECK(maxDiff(denseCsr(fill(), 9, 9, pattern), product()) < kTolerance<double>);
    a.entries[0].value = a.values[0] = 9.0;
    REQUIRE(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
    CHECK(maxDiff(denseCsr(fill(), 9, 9, pattern), product()) < kTolerance<double>);
    REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);

    REQUIRE(blasius_sparse_add_plan_d(&plan, kNoTrans, 2.0, mat, mat, &nnz) == BLASIUS_SPARSE_OK);
    auto thrice = a.dense(kNoTrans);
    for (auto& v : thrice) {
        v *= 3.0;
    }
    CHECK(maxDiff(denseCsr(fill(), 9, 9, a.pattern(kNoTrans)), thrice) < kTolerance<double>);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK); // before its plan
    REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
}

TEST_CASE("Values that cancel leave an entry with the value zero", "[sparse][spgemm]") {
    // [1 1] * [1; -1] = [0], and A - A.
    const Arrays row{
        .offsets = {0,   2  },
        .indices = {0,   1  },
        .values = {1.0, 1.0},
    };
    const Arrays col{
        .offsets = {0, 1, 2},
        .indices = {0, 0},
        .values = {1.0, -1.0},
    };
    auto* a = row.csr(1, 2);
    auto* b = col.csr(2, 1);
    blasius_sparse_plan* plan = nullptr;
    blasius_int64 nnz = 0;
    std::array<int, 2> offsets{};
    std::array<int, 2> indices{};
    std::array<double, 2> values{7.0, 7.0};
    REQUIRE(blasius_sparse_spgemm_plan(&plan, kNoTrans, a, kNoTrans, b, &nnz) == BLASIUS_SPARSE_OK);
    CHECK(nnz == 1);
    REQUIRE(blasius_sparse_plan_fill(plan, offsets.data(), indices.data(), values.data()) == BLASIUS_SPARSE_OK);
    CHECK(offsets == std::array{0, 1});
    CHECK(values == std::array{0.0, 7.0});
    REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);

    REQUIRE(blasius_sparse_add_plan_d(&plan, kNoTrans, -1.0, a, a, &nnz) == BLASIUS_SPARSE_OK);
    CHECK(nnz == 2);
    REQUIRE(blasius_sparse_plan_fill(plan, offsets.data(), indices.data(), values.data()) == BLASIUS_SPARSE_OK);
    CHECK(indices == std::array{0, 1});
    CHECK(values == std::array{0.0, 0.0});
    REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(a) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(b) == BLASIUS_SPARSE_OK);
}

TEST_CASE("A product or a sum without entries has none", "[sparse][spgemm]") {
    // The one entry of A is in a column whose row of B is empty.
    const Arrays one{
        .offsets = {0, 1, 1},
        .indices = {1},
        .values = {1.0},
    };
    const Arrays none{
        .offsets = {0, 0, 0},
        .indices = {},
        .values = {},
    };
    auto* a = one.csr(2, 2);
    auto* empty = none.csr(2, 2);
    auto* no_rows = none.csr(0, 2);
    blasius_sparse_plan* plan = nullptr;
    blasius_int64 nnz = -1;
    std::array<int, 3> offsets{7, 7, 7};
    REQUIRE(blasius_sparse_spgemm_plan(&plan, kNoTrans, a, kNoTrans, a, &nnz) == BLASIUS_SPARSE_OK);
    CHECK(nnz == 0);
    CHECK(blasius_sparse_plan_fill(plan, offsets.data(), nullptr, nullptr) == BLASIUS_SPARSE_OK);
    CHECK(offsets == std::array{0, 0, 0});
    CHECK(blasius_sparse_plan_fill(plan, nullptr, nullptr, nullptr) == BLASIUS_SPARSE_INVALID_ARG);
    REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_add_plan_d(&plan, kNoTrans, 1.0, empty, empty, &nnz) == BLASIUS_SPARSE_OK);
    CHECK(nnz == 0);
    REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    // No rows and no columns to sum over.
    REQUIRE(blasius_sparse_spgemm_plan(&plan, kNoTrans, no_rows, kNoTrans, a, &nnz) == BLASIUS_SPARSE_OK);
    CHECK(nnz == 0);
    REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    offsets = {7, 7, 7};
    REQUIRE(blasius_sparse_spgemm_plan(&plan, kTrans, no_rows, kNoTrans, no_rows, &nnz) == BLASIUS_SPARSE_OK);
    CHECK(nnz == 0);
    CHECK(blasius_sparse_plan_fill(plan, offsets.data(), nullptr, nullptr) == BLASIUS_SPARSE_OK);
    CHECK(offsets == std::array{0, 0, 0});
    REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    for (auto* mat : {a, empty, no_rows}) {
        REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    }
}

TEST_CASE("A plan never writes more entries than it announced", "[sparse][spgemm]") {
    auto& slots = sparse::SparseSlots::instance();
    REQUIRE(slots
                .registerAdapter("dropping",
                                 {.create =
                                      [](providers::SharedLibrary* /*lib*/, config::IndexWidth /*width*/) {
                                          return std::unique_ptr<sparse::Adapter>{std::make_unique<DroppingAdapter>()};
                                      }})
                .has_value());
    REQUIRE(slots.swap(LP64, "dropping").has_value());
    Arrays one{
        .offsets = {0, 1},
        .indices = {0},
        .values = {0.0},
    };
    auto* a = one.csr(1, 1);
    blasius_sparse_plan* plan = nullptr;
    blasius_int64 nnz = -1;
    REQUIRE(blasius_sparse_spgemm_plan(&plan, kNoTrans, a, kNoTrans, a, &nnz) == BLASIUS_SPARSE_OK);
    CHECK(nnz == 0);
    one.values[0] = 2.0;
    REQUIRE(blasius_sparse_values_changed(a) == BLASIUS_SPARSE_OK);
    std::array<int, 2> offsets{7, 7};
    int index = 7;
    double value = 7.0;
    CHECK(blasius_sparse_plan_fill(plan, offsets.data(), &index, &value) == BLASIUS_SPARSE_PROVIDER_FAILURE);
    CHECK((offsets == std::array{7, 7} && index == 7 && value == 7.0));
    // Nor later, when the values are no newer than the plan's.
    CHECK(blasius_sparse_plan_fill(plan, offsets.data(), &index, &value) == BLASIUS_SPARSE_PROVIDER_FAILURE);
    one.values[0] = 0.0;
    REQUIRE(blasius_sparse_values_changed(a) == BLASIUS_SPARSE_OK);
    CHECK(blasius_sparse_plan_fill(plan, offsets.data(), &index, &value) == BLASIUS_SPARSE_OK);
    CHECK(offsets == std::array{0, 0});
    REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(a) == BLASIUS_SPARSE_OK);
    REQUIRE(slots.swap(LP64, "reference").has_value());
}

TEST_CASE("The arguments of a product and a sum are checked", "[sparse][spgemm]") {
    const Stored<double, int> a(3, 4, 2, {});
    const Stored<double, blasius_int64> wide(4, 3, 2, {});
    const Stored<double, blasius_int64, int> mixed(4, 3, 2, {});
    const Stored<float, int> single(4, 3, 2, {});
    auto* mat = a.create();
    auto* other_width = wide.create();
    auto* other_index = mixed.create();
    auto* other_type = single.create();
    const auto bad_op = static_cast<blasius_sparse_op>(9); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): the case under test
    int not_a_plan = 0;
    auto* const junk =
        reinterpret_cast<blasius_sparse_plan*>(&not_a_plan); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): never read
    auto* plan = junk;
    blasius_int64 nnz = -7;
    const auto refused = [&](blasius_sparse_status st, blasius_sparse_status want) {
        CHECK(st == want);
        CHECK(plan == nullptr); // cleared, whatever it held
        CHECK(nnz == -7);
        plan = junk;
    };
    constexpr auto kInvalid = BLASIUS_SPARSE_INVALID_ARG;
    constexpr auto kMismatch = BLASIUS_SPARSE_TYPE_MISMATCH;
    refused(blasius_sparse_spgemm_plan(&plan, bad_op, mat, kTrans, mat, &nnz), kInvalid);
    refused(blasius_sparse_spgemm_plan(&plan, kNoTrans, mat, bad_op, mat, &nnz), kInvalid);
    refused(blasius_sparse_spgemm_plan(&plan, kNoTrans, nullptr, kTrans, mat, &nnz), kInvalid);
    refused(blasius_sparse_spgemm_plan(&plan, kNoTrans, mat, kTrans, nullptr, &nnz), kInvalid);
    refused(blasius_sparse_spgemm_plan(&plan, kNoTrans, mat, kTrans, mat, nullptr), kInvalid);
    refused(blasius_sparse_spgemm_plan(&plan, kNoTrans, mat, kNoTrans, mat, &nnz), kInvalid); // 3x4 * 3x4
    refused(blasius_sparse_spgemm_plan(&plan, kNoTrans, mat, kNoTrans, other_width, &nnz), kMismatch);
    refused(blasius_sparse_spgemm_plan(&plan, kNoTrans, other_width, kTrans, other_index, &nnz), kMismatch);
    refused(blasius_sparse_spgemm_plan(&plan, kNoTrans, mat, kNoTrans, other_type, &nnz), kMismatch);
    CHECK(blasius_sparse_spgemm_plan(nullptr, kNoTrans, mat, kTrans, mat, &nnz) == kInvalid);

    refused(blasius_sparse_add_plan_d(&plan, bad_op, 1.0, mat, mat, &nnz), kInvalid);
    refused(blasius_sparse_add_plan_d(&plan, kNoTrans, 1.0, nullptr, mat, &nnz), kInvalid);
    refused(blasius_sparse_add_plan_d(&plan, kNoTrans, 1.0, mat, nullptr, &nnz), kInvalid);
    refused(blasius_sparse_add_plan_d(&plan, kNoTrans, 1.0, mat, mat, nullptr), kInvalid);
    refused(blasius_sparse_add_plan_d(&plan, kTrans, 1.0, mat, mat, &nnz), kInvalid); // 4x3 + 3x4
    refused(blasius_sparse_add_plan_d(&plan, kTrans, 1.0, mat, other_width, &nnz), kMismatch);
    refused(blasius_sparse_add_plan_s(&plan, kNoTrans, 1.0F, mat, mat, &nnz), kMismatch);
    refused(blasius_sparse_add_plan_d(&plan, kNoTrans, 1.0, other_type, other_type, &nnz), kMismatch);
    refused(blasius_sparse_add_plan_z(&plan, kNoTrans, nullptr, mat, mat, &nnz), kInvalid);
    refused(blasius_sparse_add_plan_c(&plan, kNoTrans, nullptr, mat, mat, &nnz), kInvalid);
    CHECK(blasius_sparse_add_plan_d(nullptr, kNoTrans, 1.0, mat, mat, &nnz) == kInvalid);

    refused(blasius_sparse_convert_bsr_plan(&plan, bad_op, mat, 1, 1, BLASIUS_SPARSE_ROW_MAJOR, &nnz), kInvalid);
    refused(blasius_sparse_convert_bsr_plan(&plan, kNoTrans, nullptr, 1, 1, BLASIUS_SPARSE_ROW_MAJOR, &nnz), kInvalid);
    refused(blasius_sparse_convert_bsr_plan(&plan, kNoTrans, mat, 1, 1, BLASIUS_SPARSE_ROW_MAJOR, nullptr), kInvalid);
    refused(blasius_sparse_convert_bsr_plan(&plan, kNoTrans, mat, 0, 2, BLASIUS_SPARSE_ROW_MAJOR, &nnz), kInvalid);
    refused(blasius_sparse_convert_bsr_plan(&plan, kNoTrans, mat, 3, 3, BLASIUS_SPARSE_ROW_MAJOR, &nnz), kInvalid);
    refused(blasius_sparse_convert_bsr_plan(&plan, kTrans, mat, 3, 1, BLASIUS_SPARSE_ROW_MAJOR, &nnz), kInvalid);
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): an out-of-range value is the case under test
    refused(blasius_sparse_convert_bsr_plan(&plan, kNoTrans, mat, 3, 2, static_cast<blasius_sparse_layout>(0), &nnz), kInvalid);
    CHECK(blasius_sparse_convert_bsr_plan(nullptr, kNoTrans, mat, 3, 2, BLASIUS_SPARSE_ROW_MAJOR, &nnz) == kInvalid);
    for (auto* m : {mat, other_width, other_index, other_type}) {
        REQUIRE(blasius_sparse_destroy(m) == BLASIUS_SPARSE_OK);
    }

    // 32-bit indices can't count the columns of the result.
    const std::vector<blasius_int64> no_columns(2);
    blasius_sparse_desc d{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
    d.format = BLASIUS_SPARSE_FORMAT_CSC;
    d.dtype = BLASIUS_SPARSE_DTYPE_D;
    d.offset_width = BLASIUS_WIDTH_ILP64;
    d.rows = 1;
    d.cols = 1;
    d.offsets = no_columns.data();
    REQUIRE(blasius_sparse_create(&mat, &d) == BLASIUS_SPARSE_OK);
    d.format = BLASIUS_SPARSE_FORMAT_COO;
    d.rows = 4294967296;
    REQUIRE(blasius_sparse_create(&other_width, &d) == BLASIUS_SPARSE_OK);
    refused(blasius_sparse_spgemm_plan(&plan, kNoTrans, mat, kTrans, other_width, &nnz), kInvalid);
    refused(blasius_sparse_convert_bsr_plan(&plan, kTrans, other_width, 1, 1, BLASIUS_SPARSE_ROW_MAJOR, &nnz), kInvalid);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(other_width) == BLASIUS_SPARSE_OK);
}

TEMPLATE_TEST_CASE("The entries of a result are counted exactly before it is made", "[sparse][spgemm][overflow]", double, Z) {
    // Against the real number: one entry too many is an overflow, and just enough is not.
    using M = Stored<TestType, int>;
    for (const auto& [ta, tb] : pairsOf(everyMatrix(true))) {
        CAPTURE(ta.text(), tb.text());
        const M a(18, 18, 4, ta);
        const M b(18, 18, 4, tb);
        const auto va = viewOf(a.desc());
        const auto vb = viewOf(b.desc());
        const auto count = [](const std::vector<char>& pattern) { return std::accumulate(pattern.begin(), pattern.end(), 0LL); };
        for (const auto op : {kNoTrans, kTrans}) {
            const auto product = count(multiplied(a.pattern(op), b.pattern(kTrans), 18, 18, 18));
            CHECK(sparse::productExceeds(op, va, kTrans, vb, product - 1));
            CHECK_FALSE(sparse::productExceeds(op, va, kTrans, vb, product));
            auto pattern = a.pattern(op);
            const auto other = b.pattern(kNoTrans);
            for (std::size_t k = 0; k < pattern.size(); ++k) {
                if (other[k] != 0) { pattern[k] = 1; }
            }
            const auto sum = count(pattern);
            CHECK(sparse::sumExceeds(op, va, vb, sum - 1));
            CHECK_FALSE(sparse::sumExceeds(op, va, vb, sum));
        }
        if (ta.format != BLASIUS_SPARSE_FORMAT_BSR) {
            CHECK_FALSE(sparse::storedExceeds(va, 0)); // it has its own offsets
            continue;
        }
        std::vector<char> read(a.rows * a.cols);
        for (const auto& e : a.entries) {
            if (a.reads(e)) { read[(e.row * a.cols) + e.col] = 1; }
        }
        CHECK(sparse::storedExceeds(va, count(read) - 1));
        CHECK_FALSE(sparse::storedExceeds(va, count(read)));
    }
}

TEST_CASE("A result that 32-bit offsets can't count is an OVERFLOW", "[sparse][spgemm][overflow]") {
    constexpr int n = 46341; // n * n is just above INT_MAX
    static_assert(static_cast<long long>(n) * n > INT_MAX && static_cast<long long>(n) * (n - 1) <= INT_MAX);
    int not_a_plan = 0;
    auto* const junk =
        reinterpret_cast<blasius_sparse_plan*>(&not_a_plan); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): never read
    auto* plan = junk;
    blasius_int64 nnz = -7;
    const auto overflows = [&](blasius_sparse_status st) {
        CHECK(st == BLASIUS_SPARSE_OVERFLOW);
        CHECK(plan == nullptr);
        CHECK(nnz == -7);
        plan = junk;
    };

    // A full column times a full row.
    Arrays column{.offsets = counted(n + 1), .indices = std::vector<int>(n), .values = std::vector<double>(n, 1.0)};
    auto* a = column.csr(n, 1);
    overflows(blasius_sparse_spgemm_plan(&plan, kNoTrans, a, kTrans, a, &nnz));
    REQUIRE(blasius_sparse_destroy(a) == BLASIUS_SPARSE_OK);

    // One dense block, whose values nobody reads: it is one entry for BSR's offsets, and too many for any other format's.
    const std::array offsets{0, 1};
    const std::array index{0};
    const double unread_value = 0.0;
    blasius_sparse_desc d{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
    d.format = BLASIUS_SPARSE_FORMAT_BSR;
    d.dtype = BLASIUS_SPARSE_DTYPE_D;
    d.rows = d.cols = d.block_rows = d.block_cols = n;
    d.block_layout = BLASIUS_SPARSE_ROW_MAJOR;
    d.nnz = 1;
    d.offsets = offsets.data();
    d.indices = index.data();
    d.values = &unread_value;
    REQUIRE(blasius_sparse_create(&a, &d) == BLASIUS_SPARSE_OK);
    for (const auto format : {BLASIUS_SPARSE_FORMAT_CSR, BLASIUS_SPARSE_FORMAT_CSC, BLASIUS_SPARSE_FORMAT_COO}) {
        overflows(blasius_sparse_convert_plan(&plan, kNoTrans, a, format, &nnz));
    }
    overflows(blasius_sparse_add_plan_d(&plan, kNoTrans, 1.0, a, a, &nnz));
    REQUIRE(blasius_sparse_destroy(a) == BLASIUS_SPARSE_OK);
}
