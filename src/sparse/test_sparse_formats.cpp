// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_sparse_formats.cpp
 * @brief Every storage format, attribute, index base and pair of index widths on the reference
 *        provider, against a dense oracle (test_sparse_stored.hpp).
 */
#include <array>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <string_view>
#include <vector>

#include "blasius/blasius_sparse.h"
#include "test_sparse_stored.hpp"
#include "test_sparse_support.hpp"

using namespace sparse_test;

namespace {

/** @brief Call @p f with a matrix of every trait and shape, and its handle. */
template <class T, class Offset, class Index, class F>
void forEveryMatrix(F&& f) {
    for (const auto& traits : everyMatrix(true)) {
        const bool general = traits.kind == BLASIUS_SPARSE_KIND_GENERAL;
        for (const auto& [m, n] : kShapes) {
            CAPTURE(traits.text(), m, n);
            Stored<T, Offset, Index> a(m, general ? n : m, 6, traits);
            auto* mat = a.create();
            f(a, mat);
            REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
        }
    }
}

/** @brief The same for every pair of index widths. */
template <class T, class F>
void forEveryWidth(F&& f) {
    forEveryMatrix<T, int, int>(f);
    forEveryMatrix<T, blasius_int64, blasius_int64>(f);
    forEveryMatrix<T, blasius_int64, int>(f);
}

} // namespace

TEMPLATE_TEST_CASE("Products of every format and kind agree with a dense oracle", "[sparse][correctness]", float, double, C, Z) {
    forEveryWidth<TestType>([](const auto& a, const auto* mat) {
        CHECK(productError(a, mat) < kTolerance<TestType>);
        CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(mat)} == "reference");
    });
}

TEMPLATE_TEST_CASE("Triangular solves of every format agree with a dense oracle", "[sparse][correctness][solve]", float, double, C, Z) {
    forEveryWidth<TestType>([](const auto& a, const auto* mat) {
        if (a.traits.kind == BLASIUS_SPARSE_KIND_TRIANGULAR) {
            CHECK(solves(a, mat).error() < kTolerance<TestType>);
        } else {
            // Any other kind says nothing about a triangle to solve with.
            const std::vector<TestType> b(a.rows);
            std::vector<TestType> x(a.rows, TestType(7));
            const auto before = x;
            CHECK(trsv(BLASIUS_SPARSE_NO_TRANS, TestType(1), mat, b.data(), x.data()) == BLASIUS_SPARSE_INVALID_ARG);
            CHECK(trsm(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, TestType(1), mat, b.data(), 1, 1, x.data(), 1) ==
                  BLASIUS_SPARSE_INVALID_ARG);
            CHECK(x == before);
        }
    });
}

TEMPLATE_TEST_CASE("Conversions of every format and kind agree with a dense oracle", "[sparse][correctness][convert]", float, double, C,
                   Z) {
    forEveryWidth<TestType>([](auto& a, auto* mat) {
        CHECK(conversions(a, mat).error() < kTolerance<TestType>);
        CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(mat)} == "reference");
    });
}

namespace {

/** @brief The lower triangle [2 .; 3 d] in @p format, with its second diagonal entry stored as @p parts. */
template <class T>
Stored<T, int> lower2x2(blasius_sparse_format format, const std::vector<T>& parts) {
    Stored<T, int> a(0, 0, 1, {.format = format, .kind = BLASIUS_SPARSE_KIND_TRIANGULAR, .fill = BLASIUS_SPARSE_FILL_LOWER});
    a.rows = a.cols = 2;
    a.entries = {
        {0, 0, T(2)},
        {1, 0, T(3)},
    };
    for (const auto& part : parts) {
        a.entries.push_back({1, 1, part});
    }
    a.build();
    return a;
}

} // namespace

TEMPLATE_TEST_CASE("A zero on the diagonal is SINGULAR, with the output untouched", "[sparse][solve]", float, double, C, Z) {
    const std::vector<TestType> b(2, TestType(1));
    std::vector<TestType> x(2, TestType(7));
    const auto before = x;
    const auto solve = [&](const blasius_sparse_mat* mat) {
        x = before;
        const auto one = trsv(BLASIUS_SPARSE_NO_TRANS, TestType(1), mat, b.data(), x.data());
        const auto many = trsm(BLASIUS_SPARSE_COL_MAJOR, BLASIUS_SPARSE_CONJ_TRANS, TestType(1), mat, b.data(), 1, 2, x.data(), 2);
        CHECK(one == many);
        return one;
    };
    for (const auto format : kFormats) {
        CAPTURE(static_cast<int>(format));
        // Stored as zero, not stored, and two entries that cancel.
        for (const auto& parts : {
                 std::vector{TestType(0)},
                 std::vector<TestType>{},
                 std::vector{TestType(4), TestType(-4)},
        }) {
            const auto a = lower2x2<TestType>(format, parts);
            auto* mat = a.create();
            CHECK(solve(mat) == BLASIUS_SPARSE_SINGULAR);
            CHECK(x == before);
            CHECK(blasius_sparse_matrix_last_provider_name(mat) == nullptr); // nothing ran
            // A product needs no inverse.
            CHECK(spmv(BLASIUS_SPARSE_NO_TRANS, TestType(1), mat, b.data(), TestType{}, x.data()) == BLASIUS_SPARSE_OK);
            REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);

            // A unit diagonal isn't read.
            auto d = a.desc();
            d.diag = BLASIUS_SPARSE_DIAG_UNIT;
            REQUIRE(blasius_sparse_create(&mat, &d) == BLASIUS_SPARSE_OK);
            CHECK(solve(mat) == BLASIUS_SPARSE_OK);
            REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
        }
        // The diagonal is looked at again once the matrix hears of new values.
        auto a = lower2x2<TestType>(format, {TestType(0)});
        auto* mat = a.create();
        CHECK(solve(mat) == BLASIUS_SPARSE_SINGULAR);
        a.values[format == BLASIUS_SPARSE_FORMAT_CSR ? 2 : a.values.size() - 1] = TestType(4);
        REQUIRE(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
        CHECK(solve(mat) == BLASIUS_SPARSE_OK);
        REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    }
}

TEST_CASE("The arguments of a triangular solve are checked", "[sparse][solve]") {
    const auto a = lower2x2<double>(BLASIUS_SPARSE_FORMAT_CSR, {4.0});
    auto* mat = a.create();
    const std::vector<double> b(8, 1.0);
    std::vector<double> x(8, 7.0);
    const auto before = x;
    constexpr auto kNoTrans = BLASIUS_SPARSE_NO_TRANS;
    constexpr auto kRows = BLASIUS_SPARSE_ROW_MAJOR;
    constexpr auto kCols = BLASIUS_SPARSE_COL_MAJOR;
    const auto trsmStatus = [&](blasius_sparse_layout layout, blasius_int64 ncols, blasius_int64 ldb, blasius_int64 ldx) {
        return blasius_sparse_trsm_d(layout, kNoTrans, 1.0, mat, b.data(), ncols, ldb, x.data(), ldx);
    };
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): an out-of-range value is the case under test
    CHECK(blasius_sparse_trsv_d(static_cast<blasius_sparse_op>(9), 1.0, mat, b.data(), x.data()) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_trsv_d(kNoTrans, 1.0, nullptr, b.data(), x.data()) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_trsv_d(kNoTrans, 1.0, mat, nullptr, x.data()) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_trsv_d(kNoTrans, 1.0, mat, b.data(), nullptr) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_trsv_z(kNoTrans, nullptr, mat, b.data(), x.data()) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_trsv_z(kNoTrans, b.data(), mat, b.data(), x.data()) == BLASIUS_SPARSE_TYPE_MISMATCH);
    CHECK(blasius_sparse_trsm_z(kRows, kNoTrans, b.data(), mat, b.data(), 1, 1, x.data(), 1) == BLASIUS_SPARSE_TYPE_MISMATCH);
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): an out-of-range value is the case under test
    CHECK(trsmStatus(static_cast<blasius_sparse_layout>(0), 1, 2, 2) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(trsmStatus(kRows, -1, 2, 2) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(trsmStatus(kRows, 2, 1, 2) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(trsmStatus(kRows, 2, 2, 1) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(trsmStatus(kCols, 1, 1, 2) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(trsmStatus(kCols, 1, 2, 1) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(trsmStatus(kRows, 0, 0, 0) == BLASIUS_SPARSE_OK);
    CHECK(x == before);
    CHECK(trsmStatus(kRows, 1, 1, 1) == BLASIUS_SPARSE_OK);

    // A hint for a solve needs a triangle too.
    blasius_sparse_hint h{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
    h.task = BLASIUS_SPARSE_TASK_TRSV;
    h.expected_calls = 1;
    CHECK(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_OK);
    h.task = BLASIUS_SPARSE_TASK_TRSM;
    CHECK(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_INVALID_ARG); // no layout, no columns
    h.layout = kCols;
    h.ncols = 2;
    CHECK(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_OK);
    const Stored<double, int> general(3, 3, 2, {});
    auto* other = general.create();
    CHECK(blasius_sparse_optimize(other, &h) == BLASIUS_SPARSE_INVALID_ARG);
    REQUIRE(blasius_sparse_destroy(other) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

TEST_CASE("A conversion keeps each place once, in order, and a zero that is stored", "[sparse][convert]") {
    // [1 0(stored) 5; . . 2+3] with its entries out of order.
    const std::array row_ptr{0, 3, 5};
    const std::array col_ind{2, 0, 1, 2, 2};
    const std::array values{5.0, 1.0, 0.0, 2.0, 3.0};
    blasius_sparse_mat* mat = nullptr;
    REQUIRE(blasius_sparse_create_csr_d(&mat, 2, 3, 5, row_ptr.data(), col_ind.data(), values.data()) == BLASIUS_SPARSE_OK);
    blasius_sparse_plan* plan = nullptr;
    blasius_int64 nnz = 0;
    REQUIRE(blasius_sparse_convert_plan(&plan, BLASIUS_SPARSE_NO_TRANS, mat, BLASIUS_SPARSE_FORMAT_CSR, &nnz) == BLASIUS_SPARSE_OK);
    REQUIRE(nnz == 4);
    std::array<int, 3> offsets{};
    std::array<int, 4> indices{};
    std::array<double, 4> out{};
    REQUIRE(blasius_sparse_plan_fill(plan, offsets.data(), indices.data(), out.data()) == BLASIUS_SPARSE_OK);
    CHECK(offsets == std::array{0, 3, 4});
    CHECK(indices == std::array{0, 1, 2, 2});
    CHECK(out == std::array{1.0, 0.0, 5.0, 5.0});

    // The plan can be freed after its matrix.
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
}

TEST_CASE("The arguments of a conversion are checked", "[sparse][convert]") {
    const Stored<double, int> a(3, 4, 2, {});
    auto* mat = a.create();
    constexpr auto kNoTrans = BLASIUS_SPARSE_NO_TRANS;
    constexpr auto kCsr = BLASIUS_SPARSE_FORMAT_CSR;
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
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): an out-of-range value is the case under test
    refused(blasius_sparse_convert_plan(&plan, static_cast<blasius_sparse_op>(9), mat, kCsr, &nnz), BLASIUS_SPARSE_INVALID_ARG);
    refused(blasius_sparse_convert_plan(&plan, kNoTrans, nullptr, kCsr, &nnz), BLASIUS_SPARSE_INVALID_ARG);
    refused(blasius_sparse_convert_plan(&plan, kNoTrans, mat, kCsr, nullptr), BLASIUS_SPARSE_INVALID_ARG);
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): an out-of-range value is the case under test
    refused(blasius_sparse_convert_plan(&plan, kNoTrans, mat, static_cast<blasius_sparse_format>(9), &nnz), BLASIUS_SPARSE_INVALID_ARG);
    refused(blasius_sparse_convert_plan(&plan, kNoTrans, mat, BLASIUS_SPARSE_FORMAT_BSR, &nnz),
            BLASIUS_SPARSE_INVALID_ARG); // no block shape
    CHECK(blasius_sparse_convert_plan(nullptr, kNoTrans, mat, kCsr, &nnz) == BLASIUS_SPARSE_INVALID_ARG);

    REQUIRE(blasius_sparse_convert_plan(&plan, kNoTrans, mat, kCsr, &nnz) == BLASIUS_SPARSE_OK);
    std::vector<int> offsets(4);
    std::vector<int> indices(static_cast<std::size_t>(nnz));
    std::vector<double> values(static_cast<std::size_t>(nnz));
    CHECK(blasius_sparse_plan_fill(nullptr, offsets.data(), indices.data(), values.data()) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_plan_fill(plan, nullptr, indices.data(), values.data()) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_plan_fill(plan, offsets.data(), nullptr, values.data()) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_plan_fill(plan, offsets.data(), indices.data(), nullptr) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    CHECK(blasius_sparse_plan_destroy(nullptr) == BLASIUS_SPARSE_INVALID_ARG);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);

    // Nothing stored: no array is needed where nothing is written.
    const std::array<int, 3> none{};
    REQUIRE(blasius_sparse_create_csr_d(&mat, 2, 2, 0, none.data(), nullptr, nullptr) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_convert_plan(&plan, kNoTrans, mat, BLASIUS_SPARSE_FORMAT_COO, &nnz) == BLASIUS_SPARSE_OK);
    CHECK(nnz == 0);
    CHECK(blasius_sparse_plan_fill(plan, nullptr, nullptr, nullptr) == BLASIUS_SPARSE_OK);
    CHECK(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);

    // 32-bit indices can't count more rows than an int, so nothing that stores rows there is made.
    const std::array<blasius_int64, 1> row{4294967296};
    const std::array<int, 1> col{1};
    const std::array<double, 1> value{2.0};
    blasius_sparse_desc d{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
    d.format = BLASIUS_SPARSE_FORMAT_COO;
    d.dtype = BLASIUS_SPARSE_DTYPE_D;
    d.offset_width = BLASIUS_WIDTH_ILP64;
    d.rows = 8589934592;
    d.cols = 2;
    d.nnz = 1;
    d.offsets = row.data();
    d.indices = col.data();
    d.values = value.data();
    REQUIRE(blasius_sparse_create(&mat, &d) == BLASIUS_SPARSE_OK);
    plan = junk;
    nnz = -7;
    refused(blasius_sparse_convert_plan(&plan, kNoTrans, mat, BLASIUS_SPARSE_FORMAT_CSC, &nnz), BLASIUS_SPARSE_INVALID_ARG);
    refused(blasius_sparse_convert_plan(&plan, BLASIUS_SPARSE_TRANS, mat, BLASIUS_SPARSE_FORMAT_COO, &nnz), BLASIUS_SPARSE_INVALID_ARG);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}
