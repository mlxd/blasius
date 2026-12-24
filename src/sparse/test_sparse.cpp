// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_sparse.cpp
 * @brief The sparse Surface end to end through the public C API: CSR create and
 *        destroy, SpMV and SpMM at both widths, and provider selection.
 *
 * Every case runs on the reference provider. test_sparse_matrix.cpp runs the same operations on
 * other providers, oneMKL included.
 */
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <string_view>

#include "blasius/blasius_sparse.h"
#include "sparse_slots.hpp"

// Test matrix (3x3, nnz = 5, zero-based CSR):
//   [ 1 0 2 ]
//   [ 0 3 0 ]
//   [ 4 0 5 ]
namespace {
constexpr std::array<int, 4> kRowPtr{0, 2, 3, 5};
constexpr std::array<int, 5> kColInd{0, 2, 1, 0, 2};
constexpr std::array<double, 5> kValues{1.0, 2.0, 3.0, 4.0, 5.0};

constexpr std::array<std::int64_t, 4> kRowPtr64{0, 2, 3, 5};
constexpr std::array<std::int64_t, 5> kColInd64{0, 2, 1, 0, 2};
} // namespace

TEST_CASE("Sparse CSR creation and destruction", "[sparse]") {
    SECTION("Roundtrip") {
        blasius_sparse_mat* mat = nullptr;
        REQUIRE(blasius_sparse_create_csr_d(&mat, 3, 3, 5, kRowPtr.data(), kColInd.data(), kValues.data()) == BLASIUS_SPARSE_OK);
        REQUIRE(mat != nullptr);
        REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    }

    SECTION("Invalid arguments are rejected") {
        blasius_sparse_mat* mat = nullptr;
        REQUIRE(blasius_sparse_create_csr_d(nullptr, 3, 3, 5, kRowPtr.data(), kColInd.data(), kValues.data()) ==
                BLASIUS_SPARSE_INVALID_ARG);
        REQUIRE(blasius_sparse_create_csr_d(&mat, -1, 3, 5, kRowPtr.data(), kColInd.data(), kValues.data()) == BLASIUS_SPARSE_INVALID_ARG);
        REQUIRE(blasius_sparse_create_csr_d(&mat, 3, 3, 5, nullptr, kColInd.data(), kValues.data()) == BLASIUS_SPARSE_INVALID_ARG);
        REQUIRE(blasius_sparse_create_csr_d(&mat, 3, 3, 5, kRowPtr.data(), nullptr, kValues.data()) == BLASIUS_SPARSE_INVALID_ARG);
        REQUIRE(blasius_sparse_destroy(nullptr) == BLASIUS_SPARSE_INVALID_ARG);
    }
}

TEST_CASE("Sparse SpMV (LP64)", "[sparse][correctness]") {
    blasius_sparse_mat* mat = nullptr;
    REQUIRE(blasius_sparse_create_csr_d(&mat, 3, 3, 5, kRowPtr.data(), kColInd.data(), kValues.data()) == BLASIUS_SPARSE_OK);
    const std::array<double, 3> x{1.0, 2.0, 3.0};

    SECTION("y = A x (beta = 0: y is write-only)") {
        std::array<double, 3> y{1e300, 1e300, 1e300};
        REQUIRE(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, x.data(), 0.0, y.data()) == BLASIUS_SPARSE_OK);
        REQUIRE(y == std::array<double, 3>{7.0, 6.0, 19.0});
    }

    SECTION("alpha/beta accumulate") {
        std::array<double, 3> y{1.0, 1.0, 1.0};
        REQUIRE(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 2.0, mat, x.data(), 1.0, y.data()) == BLASIUS_SPARSE_OK);
        REQUIRE(y == std::array<double, 3>{15.0, 13.0, 39.0});
    }

    SECTION("y = A^T x") {
        std::array<double, 3> y{};
        REQUIRE(blasius_sparse_spmv_d(BLASIUS_SPARSE_TRANS, 1.0, mat, x.data(), 0.0, y.data()) == BLASIUS_SPARSE_OK);
        REQUIRE(y == std::array<double, 3>{13.0, 6.0, 17.0});
    }

    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

TEST_CASE("Sparse SpMV (ILP64)", "[sparse][correctness][ilp64]") {
    blasius_sparse_mat* mat = nullptr;
    REQUIRE(blasius_sparse_create_csr_d_64(&mat, 3LL, 3LL, 5LL, kRowPtr64.data(), kColInd64.data(), kValues.data()) == BLASIUS_SPARSE_OK);
    const std::array<double, 3> x{1.0, 2.0, 3.0};
    std::array<double, 3> y{};
    REQUIRE(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, x.data(), 0.0, y.data()) == BLASIUS_SPARSE_OK);
    REQUIRE(y == std::array<double, 3>{7.0, 6.0, 19.0});
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

TEST_CASE("Sparse SpMM (row-major dense)", "[sparse][correctness]") {
    blasius_sparse_mat* mat = nullptr;
    REQUIRE(blasius_sparse_create_csr_d(&mat, 3, 3, 5, kRowPtr.data(), kColInd.data(), kValues.data()) == BLASIUS_SPARSE_OK);
    // B: 3x2 row-major.
    const std::array<double, 6> b{1.0, 2.0, 3.0, 4.0, 5.0, 6.0};

    SECTION("C = A B") {
        std::array<double, 6> c{};
        REQUIRE(blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, mat, b.data(), 2, 2, 0.0, c.data(), 2) ==
                BLASIUS_SPARSE_OK);
        REQUIRE(c == std::array<double, 6>{11.0, 14.0, 9.0, 12.0, 29.0, 38.0});
    }

    SECTION("C = A^T B") {
        std::array<double, 6> c{};
        REQUIRE(blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_TRANS, 1.0, mat, b.data(), 2, 2, 0.0, c.data(), 2) ==
                BLASIUS_SPARSE_OK);
        REQUIRE(c == std::array<double, 6>{21.0, 26.0, 9.0, 12.0, 27.0, 34.0});
    }

    SECTION("Bad leading dimension is rejected") {
        std::array<double, 6> c{};
        REQUIRE(blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, mat, b.data(), 2, 1, 0.0, c.data(), 2) ==
                BLASIUS_SPARSE_INVALID_ARG);
    }

    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

namespace {

/**
 * @brief Every product of a 2x3 matrix whose rows are unsorted and hold duplicates, on the Active
 *        provider: `[2 0 4; 0 11 0]`.
 */
template <class IndexT, class Create>
void checkUnsortedDuplicates(Create create) {
    constexpr std::array<IndexT, 3> row_ptr{0, 3, 5};
    constexpr std::array<IndexT, 5> col_ind{2, 0, 2, 1, 1};
    constexpr std::array<double, 5> values{1.0, 2.0, 3.0, 5.0, 6.0};
    blasius_sparse_mat* mat = nullptr;
    REQUIRE(create(&mat, 2, 3, 5, row_ptr.data(), col_ind.data(), values.data()) == BLASIUS_SPARSE_OK);

    const std::array<double, 3> x{1.0, 2.0, 3.0};
    std::array<double, 2> y{};
    CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, x.data(), 0.0, y.data()) == BLASIUS_SPARSE_OK);
    CHECK(y == std::array<double, 2>{14.0, 22.0});
    std::array<double, 3> yt{};
    CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_TRANS, 1.0, mat, x.data(), 0.0, yt.data()) == BLASIUS_SPARSE_OK);
    CHECK(yt == std::array<double, 3>{2.0, 22.0, 4.0});

    const std::array<double, 6> b{1.0, 10.0, 2.0, 20.0, 3.0, 30.0};
    std::array<double, 4> c{};
    CHECK(blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, mat, b.data(), 2, 2, 0.0, c.data(), 2) ==
          BLASIUS_SPARSE_OK);
    CHECK(c == std::array<double, 4>{14.0, 140.0, 22.0, 220.0});
    std::array<double, 6> ct{};
    CHECK(blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_TRANS, 1.0, mat, b.data(), 2, 2, 0.0, ct.data(), 2) ==
          BLASIUS_SPARSE_OK);
    CHECK(ct == std::array<double, 6>{2.0, 20.0, 22.0, 220.0, 4.0, 40.0});

    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

} // namespace

TEST_CASE("Column indices in any order and duplicate entries are summed", "[sparse][correctness]") {
    SECTION("LP64") { checkUnsortedDuplicates<int>(&blasius_sparse_create_csr_d); }
    SECTION("ILP64") { checkUnsortedDuplicates<std::int64_t>(&blasius_sparse_create_csr_d_64); }
}

// An enum argument that is not a member is refused and touches no output,
// rather than running as no-transpose / LP64. The casts are well-defined: every public C enum
// is an `enum class … : int` under C++.
TEST_CASE("Sparse out-of-range enum arguments are INVALID_ARG", "[sparse]") {
    blasius_sparse_mat* mat = nullptr;
    REQUIRE(blasius_sparse_create_csr_d(&mat, 3, 3, 5, kRowPtr.data(), kColInd.data(), kValues.data()) == BLASIUS_SPARSE_OK);
    const std::array<double, 6> b{1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
    constexpr double kSentinel = -12345.0;

    for (const int bad : {7, -1, 3}) {
        CAPTURE(bad);
        const auto op = static_cast<blasius_sparse_op>(bad);

        std::array<double, 3> y{};
        y.fill(kSentinel);
        REQUIRE(blasius_sparse_spmv_d(op, 1.0, mat, b.data(), 0.0, y.data()) == BLASIUS_SPARSE_INVALID_ARG);
        REQUIRE(y == std::array<double, 3>{kSentinel, kSentinel, kSentinel});

        std::array<double, 6> c{};
        c.fill(kSentinel);
        REQUIRE(blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, op, 1.0, mat, b.data(), 2, 2, 0.0, c.data(), 2) ==
                BLASIUS_SPARSE_INVALID_ARG);
        REQUIRE(c == std::array<double, 6>{kSentinel, kSentinel, kSentinel, kSentinel, kSentinel, kSentinel});

        c.fill(kSentinel);
        REQUIRE(blasius_sparse_spmm_d(static_cast<blasius_sparse_layout>(bad), BLASIUS_SPARSE_NO_TRANS, 1.0, mat, b.data(), 2, 2, 0.0,
                                      c.data(), 2) == BLASIUS_SPARSE_INVALID_ARG);
        REQUIRE(c == std::array<double, 6>{kSentinel, kSentinel, kSentinel, kSentinel, kSentinel, kSentinel});

        REQUIRE(blasius_sparse_provider_name(static_cast<blasius_width>(bad)) == nullptr);
    }

    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

TEST_CASE("Sparse provider selection", "[sparse]") {
    using namespace blasius::sparse;

    SECTION("Default provider is the reference implementation") {
        REQUIRE(std::string_view{blasius_sparse_provider_name(BLASIUS_WIDTH_LP64)} == "reference");
        REQUIRE(std::string_view{blasius_sparse_provider_name(BLASIUS_WIDTH_ILP64)} == "reference");
    }

    SECTION("A matrix reports the provider it is bound to") {
        blasius_sparse_mat* mat = nullptr;
        REQUIRE(blasius_sparse_create_csr_d(&mat, 3, 3, 5, kRowPtr.data(), kColInd.data(), kValues.data()) == BLASIUS_SPARSE_OK);
        REQUIRE(std::string_view{blasius_sparse_matrix_provider_name(mat)} == "reference");
        REQUIRE(blasius_sparse_matrix_provider_name(nullptr) == nullptr);
        REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    }

    SECTION("The reference provider runs on the CPU Backend") {
        auto& slots = SparseSlots::instance();
        REQUIRE(slots.active(blasius::config::IndexWidth::LP64)->backend == BLASIUS_BACKEND_CPU);
        REQUIRE(slots.slotInfo(blasius::config::IndexWidth::LP64).backend == BLASIUS_BACKEND_CPU);
    }

    SECTION("An unknown provider name is rejected and the Slot is untouched") {
        SparseSlots slots;
        REQUIRE(blasius::toStatus(slots.swap(blasius::config::IndexWidth::LP64, "no_such_provider")) == blasius::Status::InvalidConfig);
        REQUIRE_FALSE(slots.slotInfo(blasius::config::IndexWidth::LP64).active);
    }
}
