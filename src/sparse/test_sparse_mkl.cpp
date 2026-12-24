// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_sparse_mkl.cpp
 * @brief What the MKL sparse Adapter asks of MKL, its size checks, and how the word `mkl` finds its
 *        library, over a stand-in library (test_mkl_sparse_provider.cpp), so they run without oneMKL.
 *
 * blasius_sparse_spmm_d takes 64-bit sizes and MKL's LP64 interface 32-bit ones: a size that does
 * not fit must go to the Baseline provider, not be cut to its low half.
 */
#include <array>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <complex>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "blasius/blasius_sparse.h"
#include "library_registry.hpp"
#include "sparse_slots.hpp"

using namespace blasius;
using namespace blasius::sparse;

namespace {

constexpr auto LP64 = config::IndexWidth::LP64;
constexpr auto ILP64 = config::IndexWidth::ILP64;
constexpr std::int64_t kIntMax = std::numeric_limits<int>::max();
constexpr std::int64_t kPow32 = 4294967296; // 2^32

} // namespace

TEST_CASE("The MKL sparse Adapter leaves sizes beyond 32 bits to the Baseline provider", "[sparse][mkl]") {
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(LP64, "mkl", FAKE_MKL_SPARSE).has_value());
    const auto& entry = *slots.active(LP64);
    const auto* calls = reinterpret_cast<const int*>(entry.library->symbol("fake_mkl_mm_calls"));
    const auto* sizes = reinterpret_cast<const std::int64_t*>(entry.library->symbol("fake_mkl_mm_sizes"));
    REQUIRE(calls != nullptr);
    REQUIRE(sizes != nullptr);

    constexpr std::array<int, 2> row_ptr{0, 1};
    constexpr std::array<int, 1> col_ind{0};
    constexpr std::array<double, 1> values{1.0};
    blasius_sparse_mat* mat = nullptr;
    REQUIRE(blasius_sparse_create_csr_d(&mat, 1, 1, 1, row_ptr.data(), col_ind.data(), values.data()) == BLASIUS_SPARSE_OK);
    REQUIRE(std::string_view{blasius_sparse_matrix_provider_name(mat)} == "mkl");

    // The matrix is 1x1, so with one column only the first entry of B and C is ever used.
    const double b = 3.0;
    double c = -1.0;
    const auto spmm = [&](std::int64_t ncols_b, std::int64_t ldb, std::int64_t ldc) {
        return blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, mat, &b, ncols_b, ldb, 0.0, &c, ldc);
    };

    SECTION("the Adapter calls each size that does not fit a Gap, and MKL never sees it") {
        const int before = *calls;
        const double one = 1.0;
        const double zero = 0.0;
        const MatrixView view{
            .rows = 1,
            .cols = 1,
            .nnz = 1,
            .offsets = row_ptr.data(),
            .indices = col_ind.data(),
            .values = values.data(),
        };
        void* handle = nullptr;
        REQUIRE(entry.adapter->createHandle(view, &handle) == Status::Ok);
        CHECK(entry.adapter->spmm(Layout::row_major, Op::no_trans, &one, view, handle, &b, kPow32 + 1, kPow32 + 1, &zero, &c, kPow32 + 1) ==
              Status::Unsupported);
        entry.adapter->destroyHandle(handle);
        CHECK(*calls == before);
        CHECK(c == -1.0);
    }

    SECTION("the Baseline provider serves a leading dimension that does not fit") {
        const int before = *calls;
        for (const auto& [ldb, ldc] : {
                 std::pair{kPow32 + 1,      std::int64_t{1}},
                 std::pair{std::int64_t{1}, kPow32 + 1     },
                 std::pair{kIntMax + 1,     std::int64_t{1}},
        }) {
            CAPTURE(ldb, ldc);
            c = -1.0;
            CHECK(spmm(1, ldb, ldc) == BLASIUS_SPARSE_OK);
            CHECK(c == 3.0);
            CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(mat)} == "reference");
        }
        CHECK(*calls == before);
        CHECK(std::string_view{blasius_sparse_matrix_provider_name(mat)} == "mkl");
    }

    SECTION("the largest 32-bit size passes unchanged") {
        const int before = *calls;
        CHECK(spmm(2, kIntMax, kIntMax - 1) == BLASIUS_SPARSE_OK);
        CHECK(*calls == before + 1);
        CHECK(sizes[0] == 2);
        CHECK(sizes[1] == kIntMax);
        CHECK(sizes[2] == kIntMax - 1);
        CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(mat)} == "mkl");
    }

    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    REQUIRE(slots.swap(LP64, "reference").has_value());
}

TEST_CASE("What the MKL sparse Adapter asks of MKL", "[sparse][mkl]") {
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(LP64, "mkl", FAKE_MKL_SPARSE).has_value());
    auto& library = *slots.active(LP64)->library;
    const auto fake = [&library](const char* name) { return reinterpret_cast<int*>(library.symbol(name)); };
    int& created = *fake("fake_mkl_creates");
    int& live = *fake("fake_mkl_live");
    int& optimised = *fake("fake_mkl_optimizes");
    int& status = *fake("fake_mkl_status");
    const int* const op = fake("fake_mkl_op");
    const int* const layout = fake("fake_mkl_layout");
    const auto* const hint = reinterpret_cast<const std::int64_t*>(library.symbol("fake_mkl_hint"));

    constexpr std::array<int, 2> row_ptr{0, 1};
    constexpr std::array<int, 1> col_ind{0};
    constexpr std::array<double, 1> values{2.0};
    const int live_before = live;
    optimised = 0;
    blasius_sparse_mat* mat = nullptr;
    REQUIRE(blasius_sparse_create_csr_d(&mat, 1, 1, 1, row_ptr.data(), col_ind.data(), values.data()) == BLASIUS_SPARSE_OK);
    CHECK(optimised == 0); // never unasked

    const double x = 3.0;
    double y = 0.0;

    SECTION("every op and layout reaches MKL as its own value") {
        using Expected = std::pair<blasius_sparse_op, int>;
        for (const auto& [ours, theirs] : {
                 Expected{BLASIUS_SPARSE_NO_TRANS,   10},
                 Expected{BLASIUS_SPARSE_TRANS,      11},
                 Expected{BLASIUS_SPARSE_CONJ_TRANS, 11}, // the same for a real matrix
        }) {
            CHECK(blasius_sparse_spmv_d(ours, 1.0, mat, &x, 0.0, &y) == BLASIUS_SPARSE_OK);
            CHECK(*op == theirs);
            for (const auto lay : {blasius_sparse_layout{BLASIUS_SPARSE_ROW_MAJOR}, blasius_sparse_layout{BLASIUS_SPARSE_COL_MAJOR}}) {
                CHECK(blasius_sparse_spmm_d(lay, ours, 1.0, mat, &x, 1, 1, 0.0, &y, 1) == BLASIUS_SPARSE_OK);
                CHECK(*op == theirs);
                CHECK(*layout == static_cast<int>(lay));
            }
        }
    }

    SECTION("a hint is passed on, then optimised") {
        blasius_sparse_hint h{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
        h.task = BLASIUS_SPARSE_TASK_SPMV;
        h.op = BLASIUS_SPARSE_TRANS;
        h.expected_calls = kPow32; // more than MKL's int
        REQUIRE(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_OK);
        CHECK(optimised == 1);
        CHECK(*op == 11);
        CHECK(hint[0] == 0); // no dense columns
        CHECK(hint[1] == kIntMax);

        h.task = BLASIUS_SPARSE_TASK_SPMM;
        h.op = BLASIUS_SPARSE_NO_TRANS;
        h.layout = BLASIUS_SPARSE_COL_MAJOR;
        h.ncols = 8;
        h.expected_calls = 50;
        REQUIRE(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_OK);
        CHECK(optimised == 2);
        CHECK(*op == 10);
        CHECK(*layout == 102);
        CHECK(hint[0] == 8);
        CHECK(hint[1] == 50);

        status = 6; // SPARSE_STATUS_NOT_SUPPORTED: advice MKL cannot use
        CHECK(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_OK);
        status = 4; // SPARSE_STATUS_EXECUTION_FAILED
        CHECK(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_PROVIDER_FAILURE);
    }

    SECTION("changed values make a new MKL handle and free the old one") {
        const int before = created;
        REQUIRE(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
        CHECK(created == before + 1);
        CHECK(live == live_before + 1);
    }

    SECTION("a handle MKL will not make again leaves the matrix to the Baseline provider") {
        status = 4;
        CHECK(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_PROVIDER_FAILURE);
        status = 0;
        CHECK(live == live_before);
        CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, &x, 0.0, &y) == BLASIUS_SPARSE_OK);
        CHECK(y == 6.0);
        CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(mat)} == "reference");
        // MKL takes it again the next time.
        CHECK(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
        CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, &x, 0.0, &y) == BLASIUS_SPARSE_OK);
        CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(mat)} == "mkl");
    }

    SECTION("what MKL does not support the Baseline provider serves, and a failure stays a failure") {
        status = 6;
        CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, &x, 0.0, &y) == BLASIUS_SPARSE_OK);
        CHECK(y == 6.0);
        CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(mat)} == "reference");
        status = 4;
        CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, &x, 0.0, &y) == BLASIUS_SPARSE_PROVIDER_FAILURE);
    }

    status = 0;
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    CHECK(live == live_before);
    REQUIRE(slots.swap(LP64, "reference").has_value());
}

namespace {

/** @brief spmv (@p dense false) or spmm of a 1x1 matrix, with alpha = (2, 3) and beta = (5, 7) cut to the datatype. */
blasius_sparse_status run(blasius_sparse_dtype dtype, const blasius_sparse_mat* mat, bool dense) {
    constexpr auto kOp = BLASIUS_SPARSE_CONJ_TRANS;
    constexpr auto kLayout = BLASIUS_SPARSE_COL_MAJOR;
    const auto product = [&](auto spmv, auto spmm, auto alpha, auto beta, const auto* x, auto* y) {
        return dense ? spmm(kLayout, kOp, alpha, mat, x, 1, 1, beta, y, 1) : spmv(kOp, alpha, mat, x, beta, y);
    };
    const std::complex<double> x{};
    std::complex<double> y{};
    const std::complex<float> alphac{2.0F, 3.0F};
    const std::complex<float> betac{5.0F, 7.0F};
    const std::complex<double> alphaz{2.0, 3.0};
    const std::complex<double> betaz{5.0, 7.0};
    const float xs = 0.0F;
    float ys = 0.0F;
    const double xd = 0.0;
    double yd = 0.0;
    const void* const xv = &x;
    void* const yv = &y;
    const void* const ac = &alphac;
    const void* const bc = &betac;
    const void* const az = &alphaz;
    const void* const bz = &betaz;
    if (dtype == BLASIUS_SPARSE_DTYPE_S) { return product(&blasius_sparse_spmv_s, &blasius_sparse_spmm_s, 2.0F, 5.0F, &xs, &ys); }
    if (dtype == BLASIUS_SPARSE_DTYPE_D) { return product(&blasius_sparse_spmv_d, &blasius_sparse_spmm_d, 2.0, 5.0, &xd, &yd); }
    if (dtype == BLASIUS_SPARSE_DTYPE_C) { return product(&blasius_sparse_spmv_c, &blasius_sparse_spmm_c, ac, bc, xv, yv); }
    return product(&blasius_sparse_spmv_z, &blasius_sparse_spmm_z, az, bz, xv, yv);
}

} // namespace

TEST_CASE("Each datatype and width reaches its own MKL entry points", "[sparse][mkl]") {
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(LP64, "mkl", FAKE_MKL_SPARSE).has_value());
    REQUIRE(slots.swap(ILP64, "mkl", FAKE_MKL_SPARSE).has_value());
    auto& library = *slots.active(LP64)->library;
    const auto lastCall = [&library] { return std::string{*reinterpret_cast<const char* const*>(library.symbol("fake_mkl_last_call"))}; };
    const int& op = *reinterpret_cast<const int*>(library.symbol("fake_mkl_op"));
    const auto* const scalars = reinterpret_cast<const double*>(library.symbol("fake_mkl_scalars"));
    const auto* const sizes = reinterpret_cast<const std::int64_t*>(library.symbol("fake_mkl_mm_sizes"));
    const auto* const hint = reinterpret_cast<const std::int64_t*>(library.symbol("fake_mkl_hint"));

    constexpr std::array<int, 2> row_ptr{0, 1};
    constexpr std::array<int, 1> col_ind{0};
    constexpr std::array<std::int64_t, 2> row_ptr64{0, 1};
    constexpr std::array<std::int64_t, 1> col_ind64{0};
    constexpr std::array<double, 2> values{1.0, 1.0}; // enough for any datatype

    using Datatype = std::pair<blasius_sparse_dtype, const char*>;
    for (const auto& [dtype, letter] : {
             Datatype{BLASIUS_SPARSE_DTYPE_S, "s"},
             Datatype{BLASIUS_SPARSE_DTYPE_D, "d"},
             Datatype{BLASIUS_SPARSE_DTYPE_C, "c"},
             Datatype{BLASIUS_SPARSE_DTYPE_Z, "z"},
    }) {
        for (const bool ilp64 : {false, true}) {
            const std::string prefix = std::string{"mkl_sparse_"} + letter;
            const std::string suffix = ilp64 ? "_64" : "";
            CAPTURE(prefix, suffix);
            const auto typedName = [&](const char* call) {
                std::string name = prefix;
                name += call;
                name += suffix;
                return name;
            };
            blasius_sparse_desc d{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
            d.dtype = dtype;
            d.offset_width = ilp64 ? BLASIUS_WIDTH_ILP64 : BLASIUS_WIDTH_LP64;
            d.index_width = d.offset_width;
            d.rows = d.cols = d.nnz = 1;
            d.offsets = ilp64 ? static_cast<const void*>(row_ptr64.data()) : row_ptr.data();
            d.indices = ilp64 ? static_cast<const void*>(col_ind64.data()) : col_ind.data();
            d.values = values.data();
            blasius_sparse_mat* mat = nullptr;
            REQUIRE(blasius_sparse_create(&mat, &d) == BLASIUS_SPARSE_OK);
            CHECK(std::string_view{blasius_sparse_matrix_provider_name(mat)} == "mkl");
            CHECK(lastCall() == typedName("_create_csr"));

            const bool complex = dtype == BLASIUS_SPARSE_DTYPE_C || dtype == BLASIUS_SPARSE_DTYPE_Z;
            for (const bool dense : {false, true}) {
                CHECK(run(dtype, mat, dense) == BLASIUS_SPARSE_OK);
                CHECK(lastCall() == typedName(dense ? "_mm" : "_mv"));
                CHECK(op == (complex ? 12 : 11)); // conj_trans
                CHECK(scalars[0] == 2.0);
                CHECK(scalars[1] == (complex ? 3.0 : 0.0));
                CHECK(scalars[2] == 5.0);
                CHECK(scalars[3] == (complex ? 7.0 : 0.0));
            }

            blasius_sparse_hint h{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
            h.task = BLASIUS_SPARSE_TASK_SPMV;
            h.expected_calls = kPow32;
            CHECK(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_OK);
            CHECK(lastCall() == "mkl_sparse_optimize" + suffix);
            CHECK(hint[1] == (ilp64 ? kPow32 : kIntMax));
            REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
        }
    }

    // Sizes beyond 32 bits are MKL's to take at ILP64.
    blasius_sparse_mat* mat = nullptr;
    REQUIRE(blasius_sparse_create_csr_d_64(&mat, 1, 1, 1, row_ptr64.data(), col_ind64.data(), values.data()) == BLASIUS_SPARSE_OK);
    const double b = 3.0;
    double c = -1.0;
    CHECK(blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, mat, &b, 1, kPow32, 0.0, &c, kPow32 + 1) ==
          BLASIUS_SPARSE_OK);
    CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(mat)} == "mkl");
    CHECK(sizes[1] == kPow32);
    CHECK(sizes[2] == kPow32 + 1);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    REQUIRE(slots.swap(LP64, "reference").has_value());
    REQUIRE(slots.swap(ILP64, "reference").has_value());
}

namespace {

/** @brief A 2x2 matrix [2 .; . 4] in any format, with @p Index integers. */
template <class Index>
struct Diagonal {
    std::array<Index, 3> offsets; /**< row or column offsets; COO reads the first two as rows */
    std::array<Index, 2> indices;
    std::array<double, 2> values{2.0, 4.0};
    blasius_sparse_desc desc{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set

    Diagonal(blasius_sparse_format format, int base) :
        offsets{static_cast<Index>(base), static_cast<Index>(base + 1), static_cast<Index>(base + 2)},
        indices{static_cast<Index>(base), static_cast<Index>(base + 1)} {
        desc.format = format;
        desc.dtype = BLASIUS_SPARSE_DTYPE_D;
        desc.offset_width = desc.index_width = std::is_same_v<Index, int> ? BLASIUS_WIDTH_LP64 : BLASIUS_WIDTH_ILP64;
        desc.index_base = base;
        desc.rows = desc.cols = desc.nnz = 2;
        desc.offsets = offsets.data();
        desc.indices = indices.data();
        desc.values = values.data();
    }
    ~Diagonal() = default;
    Diagonal(const Diagonal&) = delete;
    Diagonal& operator=(const Diagonal&) = delete;
    Diagonal(Diagonal&&) = delete;
    Diagonal& operator=(Diagonal&&) = delete;
};

/** @brief What the stand-in for MKL that serves one sparse Slot was last asked. */
struct MklStandIn {
    providers::SharedLibrary& library;
    std::string suffix; /**< of its names at this width */

    explicit MklStandIn(config::IndexWidth width) :
        library(*SparseSlots::instance().active(width)->library), suffix(width == ILP64 ? "_64" : "") {}

    /** @brief One of its records: @p name holds one or more values of type @p T. */
    template <class T>
    [[nodiscard]] const T* at(const char* name) const {
        return reinterpret_cast<const T*>(library.symbol(name));
    }
    [[nodiscard]] std::string lastCall() const { return *at<const char*>("fake_mkl_last_call"); }
    /** @brief The full name of @p call. */
    [[nodiscard]] std::string named(const char* call) const { return std::string{"mkl_sparse_"} + call + suffix; }
};

} // namespace

TEMPLATE_TEST_CASE("Formats, attributes, solves and conversions reach MKL", "[sparse][mkl]", int, blasius_int64) {
    constexpr bool kIlp64 = !std::is_same_v<TestType, int>;
    constexpr auto kWidth = kIlp64 ? ILP64 : LP64;
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(kWidth, "mkl", FAKE_MKL_SPARSE).has_value());
    const MklStandIn mkl(kWidth);
    const int& live = *mkl.at<int>("fake_mkl_live");
    const int& op = *mkl.at<int>("fake_mkl_op");
    const int* const descr = mkl.at<int>("fake_mkl_descr");
    const auto* const created = mkl.at<std::int64_t>("fake_mkl_created");
    const auto descrIs = [&](int type, int mode, int diag) { return descr[0] == type && descr[1] == mode && descr[2] == diag; };
    const int live_before = live;
    blasius_sparse_mat* mat = nullptr;
    const std::array<double, 2> x{1.0, 1.0};
    std::array<double, 2> y{};
    const auto spmv = [&](blasius_sparse_op o) { return blasius_sparse_spmv_d(o, 1.0, mat, x.data(), 0.0, y.data()); };
    const auto spmm = [&](blasius_sparse_layout layout, blasius_sparse_op o) {
        return blasius_sparse_spmm_d(layout, o, 1.0, mat, x.data(), 1, 2, 0.0, y.data(), 2);
    };
    const auto lastProvider = [&mat] { return std::string_view{blasius_sparse_matrix_last_provider_name(mat)}; };

    SECTION("COO, one-based") {
        const Diagonal<TestType> a(BLASIUS_SPARSE_FORMAT_COO, 1);
        REQUIRE(blasius_sparse_create(&mat, &a.desc) == BLASIUS_SPARSE_OK);
        CHECK(mkl.lastCall() == mkl.named("d_create_coo"));
        CHECK((created[0] == 1 && created[1] == 2 && created[2] == 2 && created[3] == 2));
        CHECK(spmv(BLASIUS_SPARSE_NO_TRANS) == BLASIUS_SPARSE_OK);
        CHECK(mkl.lastCall() == mkl.named("d_mv"));
        CHECK(spmm(BLASIUS_SPARSE_COL_MAJOR, BLASIUS_SPARSE_NO_TRANS) == BLASIUS_SPARSE_OK);
        CHECK(lastProvider() == "reference");
    }
    SECTION("CSC: its own handle where MKL takes it, else the transposed CSR view") {
        Diagonal<TestType> a(BLASIUS_SPARSE_FORMAT_CSC, 0);
        a.desc.kind = BLASIUS_SPARSE_KIND_SYMMETRIC;
        a.desc.fill = BLASIUS_SPARSE_FILL_LOWER;
        a.desc.diag = BLASIUS_SPARSE_DIAG_UNIT;
        REQUIRE(blasius_sparse_create(&mat, &a.desc) == BLASIUS_SPARSE_OK);
        CHECK(mkl.lastCall() == mkl.named("d_create_csc"));
        CHECK(live == live_before + 1);
        CHECK(spmv(BLASIUS_SPARSE_NO_TRANS) == BLASIUS_SPARSE_OK);
        CHECK((op == 10 && descrIs(21, 40, 51)));
        CHECK(spmm(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS) == BLASIUS_SPARSE_OK);
        CHECK((op == 10 && descrIs(21, 40, 51)));
        CHECK(live == live_before + 1);

        // By columns MKL refuses zero-based CSC: a second handle, the other operation, the other triangle.
        for (int i = 0; i < 2; ++i) {
            CHECK(spmm(BLASIUS_SPARSE_COL_MAJOR, BLASIUS_SPARSE_NO_TRANS) == BLASIUS_SPARSE_OK);
            CHECK((op == 11 && descrIs(21, 41, 51)));
            CHECK(lastProvider() == "mkl");
            CHECK(live == live_before + 2); // made once
        }
        CHECK(spmm(BLASIUS_SPARSE_COL_MAJOR, BLASIUS_SPARSE_CONJ_TRANS) == BLASIUS_SPARSE_OK);
        CHECK(op == 10);
        REQUIRE(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
        CHECK(live == live_before + 1); // both are gone, and the view waits for the next call that needs it
    }
    SECTION("solves and their hints") {
        Diagonal<TestType> a(BLASIUS_SPARSE_FORMAT_CSR, 0);
        a.desc.kind = BLASIUS_SPARSE_KIND_TRIANGULAR;
        a.desc.fill = BLASIUS_SPARSE_FILL_UPPER;
        REQUIRE(blasius_sparse_create(&mat, &a.desc) == BLASIUS_SPARSE_OK);
        CHECK(blasius_sparse_trsv_d(BLASIUS_SPARSE_TRANS, 3.0, mat, x.data(), y.data()) == BLASIUS_SPARSE_OK);
        CHECK(mkl.lastCall() == mkl.named("d_trsv"));
        CHECK((op == 11 && descrIs(23, 41, 50)));
        CHECK(*mkl.at<double>("fake_mkl_scalars") == 3.0);
        CHECK(blasius_sparse_trsm_d(BLASIUS_SPARSE_COL_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, mat, x.data(), 1, 3, y.data(), 2) ==
              BLASIUS_SPARSE_OK);
        CHECK(mkl.lastCall() == mkl.named("d_trsm"));
        CHECK((op == 10 && *mkl.at<int>("fake_mkl_layout") == 102));
        const auto* const sizes = mkl.at<std::int64_t>("fake_mkl_mm_sizes");
        CHECK((sizes[0] == 1 && sizes[1] == 3 && sizes[2] == 2));

        const auto* const hint = mkl.at<std::int64_t>("fake_mkl_hint");
        blasius_sparse_hint h{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
        h.task = BLASIUS_SPARSE_TASK_TRSV;
        h.expected_calls = 7;
        CHECK(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_OK);
        CHECK((hint[0] == 0 && hint[1] == 7 && descrIs(23, 41, 50)));
        h.task = BLASIUS_SPARSE_TASK_TRSM;
        h.layout = BLASIUS_SPARSE_ROW_MAJOR;
        h.ncols = 5;
        CHECK(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_OK);
        CHECK((hint[0] == 5 && *mkl.at<int>("fake_mkl_layout") == 101));
    }
    SECTION("a conversion, whose handle is freed") {
        const Diagonal<TestType> a(BLASIUS_SPARSE_FORMAT_CSR, 0);
        REQUIRE(blasius_sparse_create(&mat, &a.desc) == BLASIUS_SPARSE_OK);
        blasius_sparse_plan* plan = nullptr;
        blasius_int64 nnz = 0;
        REQUIRE(blasius_sparse_convert_plan(&plan, BLASIUS_SPARSE_TRANS, mat, BLASIUS_SPARSE_FORMAT_CSR, &nnz) == BLASIUS_SPARSE_OK);
        CHECK(mkl.lastCall() == mkl.named("d_export_csr"));
        CHECK(op == 11);
        CHECK(live == live_before + 1);
        CHECK(lastProvider() == "mkl");
        std::array<TestType, 2> offsets{-1, -1};
        TestType index = -1;
        double value = 0.0;
        REQUIRE(nnz == 1);
        REQUIRE(blasius_sparse_plan_fill(plan, offsets.data(), &index, &value) == BLASIUS_SPARSE_OK);
        CHECK((offsets[0] == 0 && offsets[1] == 1 && index == 0 && value == 9.0));
        REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
    }
    SECTION("an MKL without the entry points for a format or a solve leaves them to the Baseline provider") {
        // The stand-in has them in double precision only.
        Diagonal<TestType> a(BLASIUS_SPARSE_FORMAT_COO, 0);
        const std::array<float, 2> values{2.0F, 4.0F};
        a.desc.dtype = BLASIUS_SPARSE_DTYPE_S;
        a.desc.values = values.data();
        REQUIRE(blasius_sparse_create(&mat, &a.desc) == BLASIUS_SPARSE_OK);
        CHECK(std::string_view{blasius_sparse_matrix_provider_name(mat)} == "reference");
        REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);

        a.desc.format = BLASIUS_SPARSE_FORMAT_CSC;
        REQUIRE(blasius_sparse_create(&mat, &a.desc) == BLASIUS_SPARSE_OK);
        CHECK(std::string_view{blasius_sparse_matrix_provider_name(mat)} == "mkl"); // as the transposed view
        CHECK(mkl.lastCall() == mkl.named("s_create_csr"));
        const std::array<float, 2> xs{1.0F, 1.0F};
        std::array<float, 2> ys{};
        CHECK(blasius_sparse_spmv_s(BLASIUS_SPARSE_NO_TRANS, 1.0F, mat, xs.data(), 0.0F, ys.data()) == BLASIUS_SPARSE_OK);
        CHECK((mkl.lastCall() == mkl.named("s_mv") && op == 11));
        REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);

        a.desc.format = BLASIUS_SPARSE_FORMAT_CSR;
        a.desc.kind = BLASIUS_SPARSE_KIND_TRIANGULAR;
        a.desc.fill = BLASIUS_SPARSE_FILL_LOWER;
        REQUIRE(blasius_sparse_create(&mat, &a.desc) == BLASIUS_SPARSE_OK);
        CHECK(blasius_sparse_trsv_s(BLASIUS_SPARSE_NO_TRANS, 1.0F, mat, xs.data(), ys.data()) == BLASIUS_SPARSE_OK);
        CHECK(lastProvider() == "reference");
        CHECK(ys == std::array{0.5F, 0.25F});
    }
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    CHECK(live == live_before);
    REQUIRE(slots.swap(kWidth, "reference").has_value());
}

TEMPLATE_TEST_CASE("BSR, products and sums reach MKL", "[sparse][mkl][spgemm]", int, blasius_int64) {
    constexpr bool kIlp64 = !std::is_same_v<TestType, int>;
    constexpr auto kWidth = kIlp64 ? ILP64 : LP64;
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(kWidth, "mkl", FAKE_MKL_SPARSE).has_value());
    const MklStandIn mkl(kWidth);
    const int& live = *mkl.at<int>("fake_mkl_live");
    const int& op = *mkl.at<int>("fake_mkl_op");
    const int live_before = live;
    blasius_sparse_mat* mat = nullptr;
    const auto lastProvider = [&mat] { return std::string_view{blasius_sparse_matrix_last_provider_name(mat)}; };

    SECTION("BSR: square blocks, whose rows and columns MKL counts") {
        const std::array<TestType, 2> offsets{0, 1};
        const TestType index = 0;
        const std::array<double, 4> values{1.0, 2.0, 3.0, 4.0};
        blasius_sparse_desc d{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
        d.format = BLASIUS_SPARSE_FORMAT_BSR;
        d.dtype = BLASIUS_SPARSE_DTYPE_D;
        d.offset_width = d.index_width = kIlp64 ? BLASIUS_WIDTH_ILP64 : BLASIUS_WIDTH_LP64;
        d.rows = d.cols = d.block_rows = d.block_cols = 2;
        d.block_layout = BLASIUS_SPARSE_COL_MAJOR;
        d.nnz = 1;
        d.offsets = offsets.data();
        d.indices = &index;
        d.values = values.data();
        REQUIRE(blasius_sparse_create(&mat, &d) == BLASIUS_SPARSE_OK);
        CHECK(mkl.lastCall() == mkl.named("d_create_bsr"));
        const auto* const blocks = mkl.at<std::int64_t>("fake_mkl_blocks");
        const auto* const created = mkl.at<std::int64_t>("fake_mkl_created");
        CHECK((created[0] == 0 && created[1] == 1 && created[2] == 1 && blocks[0] == 102 && blocks[1] == 2));
        const std::array<double, 2> x{1.0, 1.0};
        std::array<double, 2> y{};
        CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, x.data(), 0.0, y.data()) == BLASIUS_SPARSE_OK);
        CHECK(lastProvider() == "mkl");

        // MKL ignores the leading dimensions of one column by rows.
        const std::array<double, 6> wide{1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
        std::array<double, 2> c{};
        CHECK(blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, mat, wide.data(), 1, 3, 0.0, c.data(), 1) ==
              BLASIUS_SPARSE_OK);
        CHECK(lastProvider() == "reference");
        CHECK(c == std::array{4.0, 6.0});
        CHECK(blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, mat, wide.data(), 1, 1, 0.0, c.data(), 1) ==
              BLASIUS_SPARSE_OK);
        CHECK(lastProvider() == "mkl");

        // The product of two is BSR too.
        blasius_sparse_plan* plan = nullptr;
        blasius_int64 nnz = 0;
        REQUIRE(blasius_sparse_spgemm_plan(&plan, BLASIUS_SPARSE_NO_TRANS, mat, BLASIUS_SPARSE_TRANS, mat, &nnz) == BLASIUS_SPARSE_OK);
        CHECK(mkl.lastCall() == mkl.named("d_export_bsr"));
        std::array<TestType, 3> rows{};
        std::array<TestType, 4> cols{};
        std::array<double, 4> out{};
        REQUIRE(nnz == 4);
        REQUIRE(blasius_sparse_plan_fill(plan, rows.data(), cols.data(), out.data()) == BLASIUS_SPARSE_OK);
        CHECK((rows == std::array<TestType, 3>{0, 2, 4} && cols == std::array<TestType, 4>{0, 1, 0, 1}));
        CHECK(out == std::array{1.0, 3.0, 2.0, 4.0});
        REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
        CHECK(live == live_before + 1);

        blasius_sparse_mat* other = nullptr;
        d.cols = 6;
        d.block_cols = 3; // not square
        const std::array<double, 6> six{};
        d.values = six.data();
        REQUIRE(blasius_sparse_create(&other, &d) == BLASIUS_SPARSE_OK);
        CHECK(std::string_view{blasius_sparse_matrix_provider_name(other)} == "reference");
        REQUIRE(blasius_sparse_destroy(other) == BLASIUS_SPARSE_OK);
    }
    SECTION("products and sums") {
        const Diagonal<TestType> a(BLASIUS_SPARSE_FORMAT_CSR, 0);
        const Diagonal<TestType> csc(BLASIUS_SPARSE_FORMAT_CSC, 1);
        REQUIRE(blasius_sparse_create(&mat, &a.desc) == BLASIUS_SPARSE_OK);
        blasius_sparse_mat* other = nullptr;
        REQUIRE(blasius_sparse_create(&other, &csc.desc) == BLASIUS_SPARSE_OK);
        CHECK(live == live_before + 2);
        const int* const product = mkl.at<int>("fake_mkl_product");
        blasius_sparse_plan* plan = nullptr;
        blasius_int64 nnz = 0;
        REQUIRE(blasius_sparse_spgemm_plan(&plan, BLASIUS_SPARSE_TRANS, mat, BLASIUS_SPARSE_NO_TRANS, other, &nnz) == BLASIUS_SPARSE_OK);
        CHECK(mkl.lastCall() == mkl.named("d_export_csr"));
        CHECK((op == 11 && product[0] == 11 && product[1] == 90)); // CSC as its transpose, in one stage
        const int* const descr = mkl.at<int>("fake_mkl_descr");
        CHECK((descr[0] == 20 && descr[1] == 0 && descr[2] == 0));
        CHECK(nnz == 1);
        CHECK(lastProvider() == "mkl");
        CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(other)} == "mkl");
        CHECK(live == live_before + 3); // the transposed view stays, the product is gone
        REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);

        REQUIRE(blasius_sparse_add_plan_d(&plan, BLASIUS_SPARSE_NO_TRANS, 3.0, mat, other, &nnz) == BLASIUS_SPARSE_OK);
        CHECK(op == 11); // C^T = 3 A^T + B^T
        CHECK(*mkl.at<double>("fake_mkl_scalars") == 3.0);
        CHECK(live == live_before + 3);
        REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);

        // B is on another provider: its arrays go to A's in a handle for the call.
        REQUIRE(blasius_sparse_destroy(other) == BLASIUS_SPARSE_OK);
        const auto path = slots.active(kWidth)->library_path;
        REQUIRE(slots.swap(kWidth, "reference").has_value());
        REQUIRE(blasius_sparse_create(&other, &csc.desc) == BLASIUS_SPARSE_OK);
        REQUIRE(slots.swap(kWidth, "mkl", path).has_value());
        CHECK(live == live_before + 1);
        REQUIRE(blasius_sparse_spgemm_plan(&plan, BLASIUS_SPARSE_NO_TRANS, mat, BLASIUS_SPARSE_NO_TRANS, other, &nnz) == BLASIUS_SPARSE_OK);
        CHECK(lastProvider() == "mkl");
        CHECK(std::string_view{blasius_sparse_matrix_provider_name(other)} == "reference");
        CHECK(live == live_before + 1);
        REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
        // The other way round, A's provider is the reference one.
        REQUIRE(blasius_sparse_spgemm_plan(&plan, BLASIUS_SPARSE_NO_TRANS, other, BLASIUS_SPARSE_NO_TRANS, mat, &nnz) == BLASIUS_SPARSE_OK);
        CHECK(lastProvider() == "reference");
        CHECK(nnz == 2);
        CHECK(live == live_before + 1);
        REQUIRE(blasius_sparse_plan_destroy(plan) == BLASIUS_SPARSE_OK);
        REQUIRE(blasius_sparse_destroy(other) == BLASIUS_SPARSE_OK);
    }
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    CHECK(live == live_before);
    REQUIRE(slots.swap(kWidth, "reference").has_value());
}

TEST_CASE("An MKL without the 64-bit names serves LP64 and declines ILP64 matrices", "[sparse][mkl]") {
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(LP64, "mkl", FAKE_MKL_SPARSE_LP64).has_value());
    REQUIRE(slots.swap(ILP64, "mkl", FAKE_MKL_SPARSE_LP64).has_value());

    constexpr std::array<int, 2> row_ptr{0, 1};
    constexpr std::array<int, 1> col_ind{0};
    constexpr std::array<std::int64_t, 2> row_ptr64{0, 1};
    constexpr std::array<std::int64_t, 1> col_ind64{0};
    constexpr std::array<double, 1> values{2.0};
    blasius_sparse_mat* mat = nullptr;
    blasius_sparse_mat* mat64 = nullptr;
    REQUIRE(blasius_sparse_create_csr_d(&mat, 1, 1, 1, row_ptr.data(), col_ind.data(), values.data()) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_create_csr_d_64(&mat64, 1, 1, 1, row_ptr64.data(), col_ind64.data(), values.data()) == BLASIUS_SPARSE_OK);
    CHECK(std::string_view{blasius_sparse_matrix_provider_name(mat)} == "mkl");
    CHECK(std::string_view{blasius_sparse_matrix_provider_name(mat64)} == "reference");
    const double x = 3.0;
    double y = 0.0;
    CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat64, &x, 0.0, &y) == BLASIUS_SPARSE_OK);
    CHECK(y == 6.0);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(mat64) == BLASIUS_SPARSE_OK);
    REQUIRE(slots.swap(LP64, "reference").has_value());
    REQUIRE(slots.swap(ILP64, "reference").has_value());
}

TEST_CASE("An MKL from before 2024.1 declines every matrix", "[sparse][mkl]") {
    auto& slots = SparseSlots::instance();
    REQUIRE(slots.swap(LP64, "mkl", FAKE_MKL_SPARSE_OLD).has_value());
    REQUIRE(slots.swap(ILP64, "mkl", FAKE_MKL_SPARSE_OLD).has_value());
    const auto* creates = reinterpret_cast<const int*>(slots.active(LP64)->library->symbol("fake_mkl_creates"));
    REQUIRE(creates != nullptr);

    constexpr std::array<int, 2> row_ptr{0, 1};
    constexpr std::array<int, 1> col_ind{0};
    constexpr std::array<std::int64_t, 2> row_ptr64{0, 1};
    constexpr std::array<std::int64_t, 1> col_ind64{0};
    constexpr std::array<double, 1> values{2.0};
    blasius_sparse_mat* mat = nullptr;
    blasius_sparse_mat* mat64 = nullptr;
    REQUIRE(blasius_sparse_create_csr_d(&mat, 1, 1, 1, row_ptr.data(), col_ind.data(), values.data()) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_create_csr_d_64(&mat64, 1, 1, 1, row_ptr64.data(), col_ind64.data(), values.data()) == BLASIUS_SPARSE_OK);
    for (auto* const m : {mat, mat64}) {
        CHECK(std::string_view{blasius_sparse_matrix_provider_name(m)} == "reference");
        const double x = 3.0;
        double y = 0.0;
        CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, m, &x, 0.0, &y) == BLASIUS_SPARSE_OK);
        CHECK(y == 6.0);
        REQUIRE(blasius_sparse_destroy(m) == BLASIUS_SPARSE_OK);
    }
    CHECK(*creates == 0);
    REQUIRE(slots.swap(LP64, "reference").has_value());
    REQUIRE(slots.swap(ILP64, "reference").has_value());
}

#if !defined(__linux__) || !defined(__x86_64__)
TEST_CASE("The sparse words mkl and aocl are refused on a platform without them", "[sparse][mkl]") {
    auto& slots = SparseSlots::instance();
    for (const auto* word : {"mkl", "aocl"}) {
        for (const auto width : {LP64, ILP64}) {
            CHECK(slots.swap(width, word).error() == blasius::Status::LibraryNotFound);
        }
    }
}
#endif

#if defined(__linux__) && defined(__x86_64__)
TEST_CASE("The sparse word mkl opens the library under MKLROOT, as the dense word does", "[sparse][mkl]") {
    namespace fs = std::filesystem;
    const auto root = fs::current_path() / "sparse_mklroot";
    fs::remove_all(root);
    fs::create_directories(root / "lib");
    const auto lib = root / "lib/libmkl_rt.so.3";
    fs::create_symlink(FAKE_MKL_SPARSE, lib);

    // NOLINTBEGIN(concurrency-mt-unsafe): the test sets the variable before any other thread exists
    const char* before = std::getenv("MKLROOT");
    const std::string saved = before != nullptr ? before : "";
    REQUIRE(::setenv("MKLROOT", root.c_str(), 1) == 0);
    auto& slots = SparseSlots::instance();
    const bool swapped = slots.swap(LP64, "mkl").has_value();
    if (before != nullptr) {
        ::setenv("MKLROOT", saved.c_str(), 1);
    } else {
        ::unsetenv("MKLROOT");
    }
    // NOLINTEND(concurrency-mt-unsafe)

    REQUIRE(swapped);
    CHECK(slots.active(LP64)->library->path() == lib.string());
    CHECK(slots.active(LP64)->library->symbol("fake_mkl_mm_calls") != nullptr);
    REQUIRE(slots.swap(LP64, "reference").has_value());
    fs::remove_all(root);
}
#endif
