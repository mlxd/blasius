// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_sparse_aocl.cpp
 * @brief What the AOCL-Sparse Adapter does besides computing: which library it takes for which
 *        width, new handles for new values, size checks, threads, and how the word `aocl` finds its
 *        library. It runs over the stand-in (test_aocl_sparse_provider.hpp).
 *
 * test_sparse_vendors.cpp checks the results, on the stand-in and on the library itself.
 */
#include <array>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "blasius/blasius.h"
#include "blasius/blasius_sparse.h"
#include "library_registry.hpp"
#include "sparse_slots.hpp"
#include "test_sparse_stored.hpp"

using namespace sparse_test;
using sparse::SparseSlots;

namespace {

/** @brief A counter of the stand-in library that is Active at @p width. */
int& fake(config::IndexWidth width, const char* name) {
    return *reinterpret_cast<int*>(SparseSlots::instance().active(width)->library->symbol(name));
}

/** @brief The provider @p mat is bound to. */
std::string_view providerOf(const blasius_sparse_mat* mat) { return blasius_sparse_matrix_provider_name(mat); }

/** @brief The provider that ran the last operation on @p mat. */
std::string_view ranBy(const blasius_sparse_mat* mat) { return blasius_sparse_matrix_last_provider_name(mat); }

constexpr std::int64_t kPow32 = 4294967296;

} // namespace

TEMPLATE_TEST_CASE("The AOCL-Sparse Adapter keeps, renews and frees its handles", "[sparse][aocl]", int, blasius_int64) {
    constexpr auto kWidth = std::is_same_v<TestType, int> ? LP64 : ILP64;
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(kWidth, "aocl", kWidth == LP64 ? FAKE_AOCL_SPARSE : FAKE_AOCL_SPARSE_64).has_value());
    CHECK(std::string_view{slots.active(kWidth)->adapter->name()} == "aocl");
    const int& live = fake(kWidth, "fake_aocl_live");
    const int& created = fake(kWidth, "fake_aocl_creates");
    int& status = fake(kWidth, "fake_aocl_status");
    REQUIRE(live == 0); // what found out the library's width is gone

    Stored<double, TestType> a(9, 9, 3, {.format = BLASIUS_SPARSE_FORMAT_CSC, .duplicates = false});
    auto* mat = a.create();
    REQUIRE(providerOf(mat) == "aocl");
    CHECK(live == 2); // the matrix and its descriptor

    SECTION("a second handle for the transposed view, made once") {
        const int before = created;
        CHECK(spmmError(a, mat, 1.0, 0.0) < kTolerance<double>);
        CHECK(spmmError(a, mat, 1.0, 0.0) < kTolerance<double>);
        CHECK(created == before + 1);
        CHECK(live == 4);
        a.changeValues();
        REQUIRE(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
        CHECK(live == 2);
        CHECK(created == before + 2);
        CHECK(spmmError(a, mat, 1.0, 0.0) < kTolerance<double>);
    }
    SECTION("a conversion's matrix is freed") {
        CHECK(conversions(a, mat).error() < kTolerance<double>);
        CHECK(ranBy(mat) == "aocl");
        CHECK(live == 2);
    }
    SECTION("the matrices of a product and a sum are freed, and a failure stays a failure") {
        blasius_sparse_plan* plan = nullptr;
        blasius_int64 nnz = 0;
        REQUIRE(blasius_sparse_spgemm_plan(&plan, BLASIUS_SPARSE_NO_TRANS, mat, BLASIUS_SPARSE_TRANS, mat, &nnz) == BLASIUS_SPARSE_OK);
        CHECK(ranBy(mat) == "aocl");
        CHECK(live == 4); // with the transposed view
        REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
        REQUIRE(blasius_sparse_add_plan_d(&plan, BLASIUS_SPARSE_NO_TRANS, 2.0, mat, mat, &nnz) == BLASIUS_SPARSE_OK);
        CHECK(ranBy(mat) == "aocl");
        CHECK(live == 4);
        // Values that changed are computed again when the plan is filled, and that can fail.
        REQUIRE(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
        status = 7;
        std::vector<TestType> offsets(10);
        std::vector<TestType> indices(static_cast<std::size_t>(nnz), 7);
        std::vector<double> values(static_cast<std::size_t>(nnz), 7.0);
        const auto before = values;
        CHECK(blasius_sparse_plan_fill(plan, offsets.data(), indices.data(), values.data()) == BLASIUS_SPARSE_PROVIDER_FAILURE);
        CHECK(values == before);
        status = 0;
        CHECK(blasius_sparse_plan_fill(plan, offsets.data(), indices.data(), values.data()) == BLASIUS_SPARSE_OK);
        CHECK(values != before);
        REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    }
    SECTION("a hint is passed on, then optimised") {
        const int& optimised = fake(kWidth, "fake_aocl_optimizes");
        const auto* const hint = reinterpret_cast<const std::int64_t*>(slots.active(kWidth)->library->symbol("fake_aocl_hint"));
        const int before = optimised;
        blasius_sparse_hint h{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
        h.task = BLASIUS_SPARSE_TASK_SPMV;
        h.op = BLASIUS_SPARSE_TRANS;
        h.expected_calls = kPow32;
        CHECK(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_OK);
        CHECK(optimised == before + 1);
        CHECK(hint[0] == 112);
        CHECK(hint[1] == (kWidth == LP64 ? std::numeric_limits<int>::max() : kPow32));
        h.task = BLASIUS_SPARSE_TASK_SPMM;
        h.layout = BLASIUS_SPARSE_ROW_MAJOR;
        h.ncols = 2;
        CHECK(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_OK);
        CHECK(hint[0] == 111); // on the transposed view
        status = 1;            // aoclsparse_status_not_implemented: advice it cannot use
        CHECK(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_OK);
        status = 7; // aoclsparse_status_internal_error
        CHECK(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_PROVIDER_FAILURE);
    }
    SECTION("what it has not implemented the Baseline provider serves, and a failure stays a failure") {
        status = 1;
        CHECK(spmvError(a, mat, 1.0, 0.0) < kTolerance<double>);
        CHECK(ranBy(mat) == "reference");
        status = 7;
        const std::vector<double> x(9);
        std::vector<double> y(9);
        CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, x.data(), 0.0, y.data()) == BLASIUS_SPARSE_PROVIDER_FAILURE);
    }
    SECTION("sizes beyond the library's integers go to the Baseline provider") {
        const std::array<TestType, 2> offsets{0, 1};
        const TestType index = 0;
        const double value = 3.0;
        blasius_sparse_desc d{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
        d.dtype = BLASIUS_SPARSE_DTYPE_D;
        d.offset_width = d.index_width = kWidth == LP64 ? BLASIUS_WIDTH_LP64 : BLASIUS_WIDTH_ILP64;
        d.kind = BLASIUS_SPARSE_KIND_SYMMETRIC;
        d.fill = BLASIUS_SPARSE_FILL_LOWER;
        d.rows = d.cols = d.nnz = 1;
        d.offsets = offsets.data();
        d.indices = &index;
        d.values = &value;
        const auto* const wide = kWidth == LP64 ? "reference" : "aocl";
        blasius_sparse_mat* small = nullptr;
        REQUIRE(blasius_sparse_create(&small, &d) == BLASIUS_SPARSE_OK);
        const double b = 2.0;
        double c = -1.0;
        CHECK(blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, small, &b, 1, kPow32 + 1, 0.0, &c, 1) ==
              BLASIUS_SPARSE_OK);
        CHECK(c == 6.0);
        CHECK(ranBy(small) == wide);
        REQUIRE(blasius_sparse_destroy(small) == BLASIUS_SPARSE_OK);

        d.kind = BLASIUS_SPARSE_KIND_TRIANGULAR;
        REQUIRE(blasius_sparse_create(&small, &d) == BLASIUS_SPARSE_OK);
        CHECK(blasius_sparse_trsm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 6.0, small, &b, 1, 1, &c, kPow32 + 1) ==
              BLASIUS_SPARSE_OK);
        CHECK(c == 4.0);
        CHECK(ranBy(small) == wide);
        REQUIRE(blasius_sparse_destroy(small) == BLASIUS_SPARSE_OK);
    }
    SECTION("matrices it declines") {
        const auto declined = [](const auto& stored) {
            auto* other = stored.create();
            CHECK(providerOf(other) == "reference");
            REQUIRE(blasius_sparse_destroy(other) == BLASIUS_SPARSE_OK);
        };
        declined(Stored<double, TestType>(9, 9, 3, {.format = BLASIUS_SPARSE_FORMAT_COO, .duplicates = false}));
        declined(Stored<double, TestType>(9, 9, 9, {.duplicates = true}));
        if (kWidth == ILP64) { declined(Stored<double, blasius_int64, int>(9, 9, 3, {.duplicates = false})); }
        Stored<double, TestType> empty(9, 9, 3, {.duplicates = false});
        empty.entries.clear();
        empty.build();
        declined(empty);
        const auto blocks = [](blasius_sparse_kind kind, blasius_sparse_fill fill, const Blocks& shape) {
            return Stored<double, TestType>(
                6, 6, 3, {.format = BLASIUS_SPARSE_FORMAT_BSR, .kind = kind, .fill = fill, .duplicates = false, .blocks = shape});
        };
        constexpr auto kByCols = BLASIUS_SPARSE_COL_MAJOR;
        declined(blocks(BLASIUS_SPARSE_KIND_GENERAL, BLASIUS_SPARSE_FILL_NONE, {2, 2, BLASIUS_SPARSE_ROW_MAJOR}));
        declined(blocks(BLASIUS_SPARSE_KIND_GENERAL, BLASIUS_SPARSE_FILL_NONE, {2, 3, kByCols}));
        declined(blocks(BLASIUS_SPARSE_KIND_TRIANGULAR, BLASIUS_SPARSE_FILL_LOWER, {2, 2, kByCols}));
        auto* taken = blocks(BLASIUS_SPARSE_KIND_GENERAL, BLASIUS_SPARSE_FILL_NONE, {2, 2, kByCols}).create();
        CHECK(providerOf(taken) == "aocl");
        REQUIRE(blasius_sparse_destroy(taken) == BLASIUS_SPARSE_OK);
    }
    status = 0;
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    CHECK(live == 0);
    REQUIRE(slots.swap(kWidth, "reference").has_value());
}

TEST_CASE("An AOCL-Sparse library serves the width it was built for", "[sparse][aocl]") {
    auto& slots = SparseSlots::instance();
    for (const auto* library : {FAKE_AOCL_SPARSE, FAKE_AOCL_SPARSE_64}) {
        CAPTURE(library);
        const bool lp64 = std::string_view{library} == FAKE_AOCL_SPARSE;
        REQUIRE(slots.swap(LP64, "aocl", library).has_value());
        REQUIRE(slots.swap(ILP64, "aocl", library).has_value());
        const Stored<double, int> a(9, 9, 3, {.duplicates = false});
        const Stored<double, blasius_int64> a64(9, 9, 3, {.duplicates = false});
        auto* mat = a.create();
        auto* mat64 = a64.create();
        CHECK(providerOf(mat) == (lp64 ? "aocl" : "reference"));
        CHECK(providerOf(mat64) == (lp64 ? "reference" : "aocl"));
        CHECK(productError(a, mat) < kTolerance<double>);
        CHECK(productError(a64, mat64) < kTolerance<double>);
        REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
        REQUIRE(blasius_sparse_destroy(mat64) == BLASIUS_SPARSE_OK);
    }
    REQUIRE(slots.swap(LP64, "reference").has_value());
    REQUIRE(slots.swap(ILP64, "reference").has_value());
}

TEST_CASE("The requested thread count reaches AOCL-Sparse's OpenMP", "[sparse][aocl]") {
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(LP64, "aocl", FAKE_AOCL_SPARSE).has_value());
    const int& threads = fake(LP64, "fake_aocl_threads");
    const Stored<double, int> a(9, 9, 3, {.duplicates = false});
    auto* mat = a.create();
    CHECK(spmvError(a, mat, 1.0, 0.0) < kTolerance<double>);
    CHECK(threads == 0); // none was asked for
    slots.applyNumThreads(3);
    CHECK(spmvError(a, mat, 1.0, 0.0) < kTolerance<double>);
    CHECK(threads == 3);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    REQUIRE(slots.swap(LP64, "reference").has_value());
}

#if defined(__linux__) && defined(__x86_64__)
TEST_CASE("The sparse word aocl opens the library beside the dense one of its width", "[sparse][aocl]") {
    namespace fs = std::filesystem;
    const auto root = fs::current_path() / "sparse_aoclroot";
    fs::remove_all(root);
    for (const auto& [dir, library] : {
             std::pair{"lib_LP64",  FAKE_AOCL_SPARSE   },
             std::pair{"lib_ILP64", FAKE_AOCL_SPARSE_64},
    }) {
        fs::create_directories(root / dir);
        fs::create_symlink(library, root / dir / "libaoclsparse.so");
        fs::create_symlink(library, root / dir / "libflame.so"); // found by the dense word, and not opened
    }
    // NOLINTBEGIN(concurrency-mt-unsafe): the test sets the variable before any other thread exists
    const char* before = std::getenv("AOCL_ROOT");
    const std::string saved = before != nullptr ? before : "";
    REQUIRE(::setenv("AOCL_ROOT", root.c_str(), 1) == 0);
    auto& slots = SparseSlots::instance();
    const bool swapped = slots.swap(LP64, "aocl").has_value() && slots.swap(ILP64, "aocl").has_value();
    if (before != nullptr) {
        ::setenv("AOCL_ROOT", saved.c_str(), 1);
    } else {
        ::unsetenv("AOCL_ROOT");
    }
    // NOLINTEND(concurrency-mt-unsafe)
    REQUIRE(swapped);
    CHECK(slots.active(LP64)->library->path() == (root / "lib_LP64/libaoclsparse.so").string());
    CHECK(slots.active(ILP64)->library->path() == (root / "lib_ILP64/libaoclsparse.so").string());
    REQUIRE(slots.swap(LP64, "reference").has_value());
    REQUIRE(slots.swap(ILP64, "reference").has_value());
    fs::remove_all(root);
}
#endif
