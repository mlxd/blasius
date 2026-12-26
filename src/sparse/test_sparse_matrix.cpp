// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_sparse_matrix.cpp
 * @brief A sparse matrix through the public C API, on every provider: the descriptor, each product
 *        against a dense oracle, changed values, and an operation the provider lacks.
 *
 * The same checks run in every datatype and at both index widths, on the reference provider and on
 * two fake providers registered here. test_sparse_vendors.cpp has the vendor libraries.
 */
#include <array>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "blasius/blasius.h"
#include "blasius/blasius_sparse.h"
#include "sparse_slots.hpp"
#include "test_sparse_support.hpp"

using namespace blasius;
using namespace blasius::sparse;
using namespace sparse_test;

namespace {

/**
 * @brief CSR arrays that use all the freedom the contract gives: empty rows, columns in any order
 *        and duplicates.
 */
template <class Index, class T = double>
struct Csr {
    using value_type = T;

    std::size_t rows;
    std::size_t cols;
    std::vector<Index> row_ptr{0};
    std::vector<Index> col_ind;
    std::vector<T> values;

    Csr(std::size_t m, std::size_t n, std::size_t per_row) : rows(m), cols(n) {
        Numbers numbers;
        for (std::size_t i = 0; i < m; ++i) {
            const std::size_t count = i % 5 == 3 ? 0 : 1 + numbers.integer(per_row);
            for (std::size_t k = 0; k < count; ++k) {
                col_ind.push_back(static_cast<Index>(numbers.integer(n)));
                values.push_back(numbers.value<T>());
            }
            row_ptr.push_back(static_cast<Index>(col_ind.size()));
        }
    }

    /** @brief Other values in the same structure, in the same array. */
    void changeValues() {
        for (auto& v : values) {
            v = (T(2) * v) + T(1);
        }
    }

    /** @brief op(A) as a dense row-major matrix, straight from the arrays. */
    [[nodiscard]] std::vector<T> dense(blasius_sparse_op op) const {
        const bool t = op != BLASIUS_SPARSE_NO_TRANS;
        const std::size_t width = t ? rows : cols;
        std::vector<T> d(rows * cols);
        for (std::size_t i = 0; i < rows; ++i) {
            for (auto k = static_cast<std::size_t>(row_ptr[i]); k < static_cast<std::size_t>(row_ptr[i + 1]); ++k) {
                const auto j = static_cast<std::size_t>(col_ind[k]);
                T v = values[k];
                if constexpr (is_complex<T>) {
                    if (op == BLASIUS_SPARSE_CONJ_TRANS) { v = T{v.real(), -v.imag()}; }
                }
                d[t ? (j * width) + i : (i * width) + j] += v;
            }
        }
        return d;
    }

    /** @brief The descriptor of these arrays. */
    [[nodiscard]] blasius_sparse_desc desc() const {
        blasius_sparse_desc d{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
        d.dtype = dtypeOf<T>();
        d.offset_width = std::is_same_v<Index, int> ? BLASIUS_WIDTH_LP64 : BLASIUS_WIDTH_ILP64;
        d.index_width = d.offset_width;
        d.rows = static_cast<blasius_int64>(rows);
        d.cols = static_cast<blasius_int64>(cols);
        d.nnz = static_cast<blasius_int64>(values.size());
        d.offsets = row_ptr.data();
        d.indices = col_ind.data();
        d.values = values.data();
        return d;
    }

    /** @brief A matrix over these arrays. */
    [[nodiscard]] blasius_sparse_mat* create() const {
        const auto d = desc();
        blasius_sparse_mat* mat = nullptr;
        REQUIRE(blasius_sparse_create(&mat, &d) == BLASIUS_SPARSE_OK);
        return mat;
    }
};

/**
 * @brief The products of a matrix on @p provider, then again after its values changed, @p optimised
 *        or not, and changed once more after that.
 */
template <class Index, class T>
void checkChangedValues(std::string_view provider, bool optimised) {
    CAPTURE(provider, optimised);
    Csr<Index, T> a(400, 300, 12);
    blasius_sparse_mat* mat = a.create();
    REQUIRE(std::string_view{blasius_sparse_matrix_provider_name(mat)} == provider);
    CHECK(blasius_sparse_matrix_last_provider_name(mat) == nullptr);

    for (int round = 0; round < 3; ++round) {
        CAPTURE(round);
        if (optimised) {
            for (const auto& h : everyHint()) {
                REQUIRE(blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_OK);
            }
        }
        CHECK(productError(a, mat) < kTolerance<T>);
        CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(mat)} == provider);
        a.changeValues();
        REQUIRE(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
    }
    CHECK(productError(a, mat) < kTolerance<T>); // and with nothing optimised since the change
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

/** @brief Matrices alive on the copying provider. */
int g_copies = 0;

/**
 * @brief A provider that computes from a private copy of the values, as an optimised vendor handle
 *        may: it only sees a change it is told of.
 */
class CopyingAdapter : public Adapter {
  public:
    [[nodiscard]] const char* name() const override { return "copying"; }
    Status createHandle(const MatrixView& mat, void** handle) override {
        *handle = withValueType(mat.dtype, [&]<class T>(std::type_identity<T> /*type*/) {
            const auto bytes = std::as_bytes(std::span(static_cast<const T*>(mat.values), static_cast<std::size_t>(mat.nnz)));
            // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): destroyHandle() frees it
            return new std::vector<std::byte>(bytes.begin(), bytes.end());
        });
        ++g_copies;
        return Status::Ok;
    }
    void destroyHandle(void* handle) override {
        if (handle == nullptr) { return; }
        --g_copies;
        delete static_cast<std::vector<std::byte>*>(handle); // NOLINT(cppcoreguidelines-owning-memory): from createHandle()
    }
    Status spmv(Op op, const void* alpha, const MatrixView& mat, void* handle, const void* x, const void* beta, void* y) override {
        return referenceProvider().spmv(op, alpha, copied(mat, handle), nullptr, x, beta, y);
    }
    Status spmm(Layout layout, Op op, const void* alpha, const MatrixView& mat, void* handle, const void* b, long long ncols_b,
                long long ldb, const void* beta, void* c, long long ldc) override {
        return referenceProvider().spmm(layout, op, alpha, copied(mat, handle), nullptr, b, ncols_b, ldb, beta, c, ldc);
    }

  private:
    /** @brief @p mat with the values this provider copied. */
    static MatrixView copied(MatrixView mat, void* handle) {
        mat.values = static_cast<const std::vector<std::byte>*>(handle)->data();
        return mat;
    }
};

/** @brief The copying provider without spmm: a Gap. */
class NoSpmmAdapter final : public CopyingAdapter {
  public:
    [[nodiscard]] const char* name() const override { return "no_spmm"; }
    Status spmm(Layout /*layout*/, Op /*op*/, const void* /*alpha*/, const MatrixView& /*mat*/, void* /*handle*/, const void* /*b*/,
                long long /*ncols_b*/, long long /*ldb*/, const void* /*beta*/, void* /*c*/, long long /*ldc*/) override {
        return Status::Unsupported;
    }
};

/** @brief Factory of an Adapter that needs no library. */
template <class A>
std::unique_ptr<Adapter> make(providers::SharedLibrary* /*lib*/, config::IndexWidth /*width*/) {
    return std::make_unique<A>();
}

/** @brief The process's sparse Slots with the fakes registered, back on the reference provider afterwards. */
class Slots {
  public:
    Slots() {
        static std::once_flag once;
        std::call_once(once, [this] {
            REQUIRE(slots_.registerAdapter("copying", {.create = &make<CopyingAdapter>}).has_value());
            REQUIRE(slots_.registerAdapter("no_spmm", {.create = &make<NoSpmmAdapter>}).has_value());
        });
    }
    ~Slots() {
        (void)slots_.swap(LP64, "reference");
        (void)slots_.swap(ILP64, "reference");
    }
    Slots(const Slots&) = delete;
    Slots(Slots&&) = delete;
    Slots& operator=(const Slots&) = delete;
    Slots& operator=(Slots&&) = delete;

    /** @brief Make @p provider Active at both widths. @return Whether it could be. */
    bool use(std::string_view provider, std::string_view library = {}) {
        return slots_.swap(LP64, provider, library).has_value() && slots_.swap(ILP64, provider, library).has_value();
    }

  private:
    SparseSlots& slots_{SparseSlots::instance()};
};

} // namespace

TEMPLATE_TEST_CASE("Every product agrees with a dense oracle", "[sparse][correctness]", float, double, C, Z) {
    Slots slots;
    for (const std::string_view provider : {"reference", "copying"}) {
        CAPTURE(provider);
        REQUIRE(slots.use(provider));
        for (const auto& [m, n] : kShapes) {
            CAPTURE(m, n);
            const Csr<int, TestType> a(m, n, 6);
            const Csr<blasius_int64, TestType> a64(m, n, 6);
            auto* mat = a.create();
            auto* mat64 = a64.create();
            CHECK(productError(a, mat) < kTolerance<TestType>);
            CHECK(productError(a64, mat64) < kTolerance<TestType>);
            CHECK(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
            CHECK(blasius_sparse_destroy(mat64) == BLASIUS_SPARSE_OK);
        }
    }
}

namespace {

/**
 * @brief The three forms of A = [1+2i 3-i; 0 2i] times x = (1, i), worked out by hand on the Active
 *        provider: the conjugate of the entries and only that separates A^H from A^T.
 */
template <class Index, class T>
void checkConjugateTranspose() {
    Csr<Index, T> a(2, 2, 1);
    a.row_ptr = {0, 2, 3};
    a.col_ind = {0, 1, 1};
    a.values = {
        T{1, 2 },
        T{3, -1},
        T{0, 2 },
    };
    auto* mat = a.create();
    const std::vector<T> x{
        T{1, 0},
        T{0, 1},
    };
    const auto product = [&](blasius_sparse_op op) {
        std::vector<T> y(2);
        CHECK(spmv(op, T(1), mat, x.data(), T{}, y.data()) == BLASIUS_SPARSE_OK);
        std::vector<T> c(2);
        CHECK(spmm(BLASIUS_SPARSE_COL_MAJOR, op, T(1), mat, x.data(), 1, 2, T{}, c.data(), 2) == BLASIUS_SPARSE_OK);
        CHECK(c == y);
        return y;
    };
    CHECK(product(BLASIUS_SPARSE_NO_TRANS) ==
          std::vector<T>{
              T{2,  5},
              T{-2, 0}
    });
    CHECK(product(BLASIUS_SPARSE_TRANS) ==
          std::vector<T>{
              T{1, 2 },
              T{1, -1}
    });
    CHECK(product(BLASIUS_SPARSE_CONJ_TRANS) ==
          std::vector<T>{
              T{1, -2},
              T{5, 1 }
    });
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

} // namespace

TEMPLATE_TEST_CASE("The conjugate transpose conjugates the entries", "[sparse][correctness]", C, Z) {
    checkConjugateTranspose<int, TestType>();
    checkConjugateTranspose<blasius_int64, TestType>();
}

TEMPLATE_TEST_CASE("Changed values are used once the matrix is told", "[sparse]", float, double, C, Z) {
    Slots slots;
    for (const std::string_view provider : {"reference", "copying"}) {
        REQUIRE(slots.use(provider));
        for (const bool optimised : {false, true}) {
            checkChangedValues<int, TestType>(provider, optimised);
            checkChangedValues<blasius_int64, TestType>(provider, optimised);
        }
    }
    CHECK(g_copies == 0);

    // The copying provider is what makes the cases above say something: untold, it stays stale.
    Csr<int, TestType> a(17, 9, 6);
    auto* mat = a.create();
    a.changeValues();
    CHECK(productError(a, mat) > 1e-2);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

TEMPLATE_TEST_CASE("An operation of another datatype is refused", "[sparse]", float, double, C, Z) {
    const Csr<int, TestType> a(3, 3, 3);
    auto* mat = a.create();
    // Large enough for every datatype.
    const std::vector<Z> in(9);
    std::vector<Z> out(9, Z(-1));
    const auto before = out;
    const auto check = [&]<class T>(std::type_identity<T> /*type*/) {
        const auto* x = reinterpret_cast<const T*>(in.data()); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): zeros in any type
        auto* y = reinterpret_cast<T*>(out.data());            // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): never written
        if constexpr (!std::is_same_v<T, TestType>) {
            CHECK(spmv(BLASIUS_SPARSE_NO_TRANS, T(1), mat, x, T{}, y) == BLASIUS_SPARSE_TYPE_MISMATCH);
            CHECK(spmm(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, T(1), mat, x, 1, 1, T{}, y, 1) == BLASIUS_SPARSE_TYPE_MISMATCH);
            // An argument that is wrong in itself comes first.
            CHECK(spmv(BLASIUS_SPARSE_NO_TRANS, T(1), mat, nullptr, T{}, y) == BLASIUS_SPARSE_INVALID_ARG);
            CHECK(spmm(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, T(1), mat, x, 2, 1, T{}, y, 2) == BLASIUS_SPARSE_INVALID_ARG);
        }
    };
    check(std::type_identity<float>{});
    check(std::type_identity<double>{});
    check(std::type_identity<C>{});
    check(std::type_identity<Z>{});
    CHECK(out == before);
    CHECK(blasius_sparse_matrix_last_provider_name(mat) == nullptr);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

TEST_CASE("A complex scalar passed as NULL is INVALID_ARG", "[sparse]") {
    const Csr<int, C> a(3, 3, 3);
    const Csr<int, Z> az(3, 3, 3);
    auto* mat = a.create();
    auto* matz = az.create();
    const std::vector<Z> x(3);
    std::vector<Z> y(3, Z(-1));
    const auto before = y;
    const C one(1);
    const Z onez(1);
    constexpr auto kNoTrans = BLASIUS_SPARSE_NO_TRANS;
    constexpr auto kRows = BLASIUS_SPARSE_ROW_MAJOR;
    CHECK(blasius_sparse_spmv_c(kNoTrans, nullptr, mat, x.data(), &one, y.data()) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_spmv_c(kNoTrans, &one, mat, x.data(), nullptr, y.data()) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_spmv_z(kNoTrans, nullptr, matz, x.data(), &onez, y.data()) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_spmv_z(kNoTrans, &onez, matz, x.data(), nullptr, y.data()) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_spmm_c(kRows, kNoTrans, nullptr, mat, x.data(), 1, 1, &one, y.data(), 1) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_spmm_c(kRows, kNoTrans, &one, mat, x.data(), 1, 1, nullptr, y.data(), 1) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_spmm_z(kRows, kNoTrans, nullptr, matz, x.data(), 1, 1, &onez, y.data(), 1) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_spmm_z(kRows, kNoTrans, &onez, matz, x.data(), 1, 1, nullptr, y.data(), 1) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(y == before);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(matz) == BLASIUS_SPARSE_OK);
}

TEST_CASE("The short forms make a matrix of their datatype and width", "[sparse]") {
    // Each short form's matrix gives the products of the arrays it was given.
    const auto check = [](const auto& a, auto create) {
        blasius_sparse_mat* mat = nullptr;
        using Size = std::remove_cvref_t<decltype(a.row_ptr[0])>;
        using T = std::remove_cvref_t<decltype(a.values[0])>;
        REQUIRE(create(&mat, static_cast<Size>(a.rows), static_cast<Size>(a.cols), static_cast<Size>(a.values.size()), a.row_ptr.data(),
                       a.col_ind.data(), a.values.data()) == BLASIUS_SPARSE_OK);
        CHECK(productError(a, mat) < kTolerance<T>);
        REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    };
    check(Csr<int, float>(17, 9, 6), &blasius_sparse_create_csr_s);
    check(Csr<int, double>(17, 9, 6), &blasius_sparse_create_csr_d);
    check(Csr<int, C>(17, 9, 6), &blasius_sparse_create_csr_c);
    check(Csr<int, Z>(17, 9, 6), &blasius_sparse_create_csr_z);
    check(Csr<blasius_int64, float>(17, 9, 6), &blasius_sparse_create_csr_s_64);
    check(Csr<blasius_int64, double>(17, 9, 6), &blasius_sparse_create_csr_d_64);
    check(Csr<blasius_int64, C>(17, 9, 6), &blasius_sparse_create_csr_c_64);
    check(Csr<blasius_int64, Z>(17, 9, 6), &blasius_sparse_create_csr_z_64);
}

TEST_CASE("The Baseline provider serves an operation the matrix's provider lacks", "[sparse]") {
    Slots slots;
    REQUIRE(slots.use("no_spmm"));
    const GapLog log;
    Csr<int> a(17, 9, 6);
    auto* mat = a.create();
    const auto lastProvider = [&mat] { return std::string_view{blasius_sparse_matrix_last_provider_name(mat)}; };

    CHECK(spmvError(a, mat, 1.0, 0.0) < kTolerance<double>);
    CHECK(lastProvider() == "no_spmm");
    CHECK(log.records().empty());

    CHECK(spmmError(a, mat, -1.5, 0.5) < kTolerance<double>);
    CHECK(lastProvider() == "reference");
    CHECK(std::string_view{blasius_sparse_matrix_provider_name(mat)} == "no_spmm"); // still bound there
    CHECK(spmvError(a, mat, 1.0, 0.0) < kTolerance<double>);
    CHECK(lastProvider() == "no_spmm");

    // The call that is served elsewhere uses the values of now, too.
    a.changeValues();
    REQUIRE(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
    CHECK(spmmError(a, mat, 1.0, 0.0) < kTolerance<double>);

    // A call that fails leaves the name alone.
    double c = 0.0;
    CHECK(blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, nullptr, 0.0, &c) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(lastProvider() == "reference");

    // Logged once for the operation, whatever the number of calls and matrices.
    auto* second = a.create();
    CHECK(spmmError(a, second, 1.0, 0.0) < kTolerance<double>);
    CHECK(log.records() == std::vector<std::string>{"no_spmm/spmm/reference"});

    REQUIRE(blasius_sparse_destroy(second) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    CHECK(g_copies == 0);
    CHECK(blasius_sparse_matrix_last_provider_name(nullptr) == nullptr);
}

// Hidden: CTest runs it with BLASIUS_SPARSE_BASELINE=copying, which only a new process reads.
TEST_CASE("A configured Baseline provider serves the operation, and hears of changed values", "[.][configured_baseline]") {
    Slots slots;
    REQUIRE(SparseSlots::instance().baseline(LP64).name == "copying");
    REQUIRE(slots.use("no_spmm"));
    Csr<int> a(17, 9, 6);
    auto* mat = a.create();
    CHECK(g_copies == 1); // nothing at the Baseline provider before a Gap needs it
    for (int round = 0; round < 2; ++round) {
        CHECK(spmmError(a, mat, 1.0, 0.0) < kTolerance<double>);
        CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(mat)} == "copying");
        CHECK(g_copies == 2);
        a.changeValues();
        REQUIRE(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
    }
    CHECK(spmmError(a, mat, 1.0, 0.0) < kTolerance<double>);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    CHECK(g_copies == 0);
}

TEST_CASE("A descriptor is refused as invalid or as not served", "[sparse]") {
    const Csr<int> a(3, 4, 3);
    const Csr<blasius_int64> a64(3, 4, 3);
    // Every failure clears the caller's pointer, whatever it held.
    const auto create = [](const blasius_sparse_desc& d) {
        auto* mat = reinterpret_cast<blasius_sparse_mat*>(&g_copies); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): never read
        const auto st = blasius_sparse_create(&mat, &d);
        if (st == BLASIUS_SPARSE_OK) {
            REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
        } else {
            REQUIRE(mat == nullptr);
        }
        return st;
    };
    auto d = a.desc();
    REQUIRE(create(d) == BLASIUS_SPARSE_OK);
    REQUIRE(create(a64.desc()) == BLASIUS_SPARSE_OK);

    SECTION("null arguments") {
        blasius_sparse_mat* mat = nullptr;
        CHECK(blasius_sparse_create(nullptr, &d) == BLASIUS_SPARSE_INVALID_ARG);
        CHECK(blasius_sparse_create(&mat, nullptr) == BLASIUS_SPARSE_INVALID_ARG);
    }
    SECTION("a zeroed descriptor has no datatype") {
        const blasius_sparse_desc zeroed{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
        CHECK(create(zeroed) == BLASIUS_SPARSE_INVALID_ARG);
    }
    SECTION("a value that is not a member") {
        const int bad = GENERATE(-1, 9);
        const auto changed = [&](auto blasius_sparse_desc::* field) {
            auto e = d;
            e.*field = static_cast<std::remove_reference_t<decltype(e.*field)>>(bad);
            return create(e);
        };
        CHECK(changed(&blasius_sparse_desc::format) == BLASIUS_SPARSE_INVALID_ARG);
        CHECK(changed(&blasius_sparse_desc::dtype) == BLASIUS_SPARSE_INVALID_ARG);
        CHECK(changed(&blasius_sparse_desc::offset_width) == BLASIUS_SPARSE_INVALID_ARG);
        CHECK(changed(&blasius_sparse_desc::index_width) == BLASIUS_SPARSE_INVALID_ARG);
        CHECK(changed(&blasius_sparse_desc::index_base) == BLASIUS_SPARSE_INVALID_ARG);
        CHECK(changed(&blasius_sparse_desc::kind) == BLASIUS_SPARSE_INVALID_ARG);
        CHECK(changed(&blasius_sparse_desc::fill) == BLASIUS_SPARSE_INVALID_ARG);
        CHECK(changed(&blasius_sparse_desc::diag) == BLASIUS_SPARSE_INVALID_ARG);
        CHECK(changed(&blasius_sparse_desc::block_layout) == BLASIUS_SPARSE_INVALID_ARG);
    }
    SECTION("sizes and arrays") {
        d.rows = -1;
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
        d = a.desc();
        d.cols = -1;
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
        d = a.desc();
        d.nnz = -1;
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
        d = a.desc();
        d.cols = std::int64_t{4294967296}; // 32-bit indices cannot count them
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
        d = a.desc();
        d.offsets = nullptr;
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
        d = a.desc();
        d.values = nullptr;
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
    }
    SECTION("fields that contradict each other") {
        d.index_width = BLASIUS_WIDTH_ILP64; // indices wider than offsets
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
        d = a.desc();
        d.fill = BLASIUS_SPARSE_FILL_LOWER; // a triangle of a general matrix
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
        d = a.desc();
        d.diag = BLASIUS_SPARSE_DIAG_UNIT;
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
        d = a.desc();
        d.block_rows = 2; // blocks without BSR
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
    }
    SECTION("a matrix that is not general has a triangle and is square") {
        const Csr<int> square(4, 4, 3);
        for (const auto kind : {BLASIUS_SPARSE_KIND_SYMMETRIC, BLASIUS_SPARSE_KIND_HERMITIAN, BLASIUS_SPARSE_KIND_TRIANGULAR}) {
            d = square.desc();
            d.kind = kind;
            CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG); // which triangle?
            d.fill = BLASIUS_SPARSE_FILL_UPPER;
            CHECK(create(d) == BLASIUS_SPARSE_OK);
            d.diag = BLASIUS_SPARSE_DIAG_UNIT;
            CHECK(create(d) == BLASIUS_SPARSE_OK);
            d = a.desc(); // 3x4
            d.kind = kind;
            d.fill = BLASIUS_SPARSE_FILL_UPPER;
            CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
        }
    }
    SECTION("32-bit indices can't count a dimension beyond 32 bits, whatever the offsets are") {
        d = a64.desc();
        d.index_width = BLASIUS_WIDTH_LP64;
        d.cols = std::int64_t{4294967296};
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
        d.format = BLASIUS_SPARSE_FORMAT_COO;
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
        d.cols = 4;
        d.rows = std::int64_t{4294967296}; // the row indices are 64-bit offsets
        d.nnz = 0;
        CHECK(create(d) == BLASIUS_SPARSE_OK);
    }
    SECTION("a COO matrix without entries needs no arrays") {
        d = {}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
        d.format = BLASIUS_SPARSE_FORMAT_COO;
        d.dtype = BLASIUS_SPARSE_DTYPE_D;
        d.rows = d.cols = 2;
        CHECK(create(d) == BLASIUS_SPARSE_OK);
        d.nnz = 1;
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG);
    }
    SECTION("blocks have a shape that divides the matrix, and a layout") {
        const std::array block_ptr{0, 1};
        const std::array block_ind{0};
        const std::vector<double> values(12, 1.0);
        d = a.desc(); // 3x4
        d.format = BLASIUS_SPARSE_FORMAT_BSR;
        CHECK(create(d) == BLASIUS_SPARSE_INVALID_ARG); // no blocks
        d.block_rows = 3;
        d.block_cols = 4;
        d.block_layout = BLASIUS_SPARSE_COL_MAJOR;
        d.nnz = 1;
        d.offsets = block_ptr.data();
        d.indices = block_ind.data();
        d.values = values.data();
        CHECK(create(d) == BLASIUS_SPARSE_OK);
        const auto refused = [&](auto change) {
            auto e = d;
            change(e);
            return create(e) == BLASIUS_SPARSE_INVALID_ARG;
        };
        CHECK(refused([](auto& e) { e.block_rows = 2; }));
        CHECK(refused([](auto& e) { e.block_cols = 3; }));
        CHECK(refused([](auto& e) { e.block_rows = 0; }));
        CHECK(refused([](auto& e) { e.block_cols = -4; }));
        // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): the case under test
        CHECK(refused([](auto& e) { e.block_layout = static_cast<blasius_sparse_layout>(0); }));
        CHECK(refused([](auto& e) { e.kind = BLASIUS_SPARSE_KIND_TRIANGULAR; })); // not square, and no triangle
        d.offset_width = BLASIUS_WIDTH_ILP64;
        d.cols = std::int64_t{4294967296}; // the indices count blocks
        d.nnz = 0;
        CHECK(create(d) == BLASIUS_SPARSE_OK);
        CHECK(refused([](auto& e) { e.block_cols = 1; }));
    }
}

TEST_CASE("A hint is checked before the provider sees it", "[sparse]") {
    const Csr<int> a(3, 4, 3);
    auto* mat = a.create();
    blasius_sparse_hint good{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
    good.task = BLASIUS_SPARSE_TASK_SPMM;
    good.layout = BLASIUS_SPARSE_COL_MAJOR;
    good.ncols = 2;
    good.expected_calls = 10;
    REQUIRE(blasius_sparse_optimize(mat, &good) == BLASIUS_SPARSE_OK);

    const auto refused = [&](auto change) {
        auto h = good;
        change(h);
        return blasius_sparse_optimize(mat, &h) == BLASIUS_SPARSE_INVALID_ARG;
    };
    const int bad = GENERATE(0, 9);
    CHECK(refused([&](auto& h) { h.task = static_cast<blasius_sparse_task>(bad); }));
    CHECK(refused([&](auto& h) { h.layout = static_cast<blasius_sparse_layout>(bad); }));
    CHECK(refused([&](auto& h) { h.op = static_cast<blasius_sparse_op>(bad + 3); })); // 0 to 2 are members
    CHECK(refused([](auto& h) { h.ncols = 0; }));
    CHECK(refused([](auto& h) { h.expected_calls = 0; }));
    CHECK(blasius_sparse_optimize(mat, nullptr) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_optimize(nullptr, &good) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(blasius_sparse_values_changed(nullptr) == BLASIUS_SPARSE_INVALID_ARG);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

TEST_CASE("The leading dimensions are checked by layout", "[sparse]") {
    // op(A) is 5x2 or 2x5; one dense column.
    const Csr<int> a(5, 2, 2);
    auto* mat = a.create();
    const std::vector<double> b(16, 1.0);
    std::vector<double> c(16, -1.0);
    const auto spmm = [&](blasius_sparse_layout layout, blasius_sparse_op op, blasius_int64 ldb, blasius_int64 ldc) {
        return blasius_sparse_spmm_d(layout, op, 1.0, mat, b.data(), 1, ldb, 0.0, c.data(), ldc);
    };
    CHECK(spmm(BLASIUS_SPARSE_COL_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1, 5) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(spmm(BLASIUS_SPARSE_COL_MAJOR, BLASIUS_SPARSE_NO_TRANS, 2, 4) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(spmm(BLASIUS_SPARSE_COL_MAJOR, BLASIUS_SPARSE_CONJ_TRANS, 4, 2) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(spmm(BLASIUS_SPARSE_COL_MAJOR, BLASIUS_SPARSE_CONJ_TRANS, 5, 1) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(spmm(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 0, 1) == BLASIUS_SPARSE_INVALID_ARG);
    CHECK(c == std::vector<double>(16, -1.0));
    CHECK(spmm(BLASIUS_SPARSE_COL_MAJOR, BLASIUS_SPARSE_NO_TRANS, 2, 5) == BLASIUS_SPARSE_OK);
    CHECK(spmm(BLASIUS_SPARSE_COL_MAJOR, BLASIUS_SPARSE_CONJ_TRANS, 5, 2) == BLASIUS_SPARSE_OK);
    CHECK(spmm(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1, 1) == BLASIUS_SPARSE_OK);
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

TEST_CASE("Every sparse status has a name", "[sparse]") {
    CHECK(std::string_view{blasius_sparse_status_string(BLASIUS_SPARSE_TYPE_MISMATCH)} == "type mismatch");
    CHECK(std::string_view{blasius_sparse_status_string(BLASIUS_SPARSE_SINGULAR)} == "singular matrix");
    CHECK(std::string_view{blasius_sparse_status_string(BLASIUS_SPARSE_OVERFLOW)} == "too many entries for the offsets");
    const int unknown = GENERATE(-1, 99);
    CHECK(std::string_view{blasius_sparse_status_string(static_cast<blasius_sparse_status>(unknown))} == "unknown status");
}
