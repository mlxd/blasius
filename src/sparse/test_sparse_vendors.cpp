// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_sparse_vendors.cpp
 * @brief Every format, attribute, index base and operation on the vendor libraries, against a dense
 *        oracle and the reference provider, and which of them the vendor runs.
 *
 * The libraries are not part of BLASius. The environment names them, else the provider's word finds
 * them, else the cases skip:
 * - BLASIUS_TEST_MKL_LIB: oneMKL's libmkl_rt, which serves both index widths;
 * - BLASIUS_TEST_AOCL_SPARSE_LIB: libaoclsparse, of which one library serves one width.
 *
 * The view of a CSC matrix as a CSR one (borrowed_arrays.hpp) is checked here without them too.
 */
#include <array>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "blasius/blasius_sparse.h"
#include "borrowed_arrays.hpp"
#include "sparse_slots.hpp"
#include "test_sparse_products.hpp"
#include "test_sparse_stored.hpp"
#include "test_sparse_support.hpp"

using namespace sparse_test;
using sparse::SparseSlots;

namespace {

/** @brief A vendor's provider word and the environment variable that names its library. */
struct Vendor {
    const char* word;
    const char* variable;

    /** @brief Make it the Active provider at both widths, or skip the case. */
    void use() const {
        const char* const lib = std::getenv(variable); // NOLINT(concurrency-mt-unsafe): one thread, before any call
        const std::string_view path = lib != nullptr ? lib : "";
        auto& slots = SparseSlots::instance();
        const bool found = slots.swap(LP64, word, path).has_value() && slots.swap(ILP64, word, path).has_value();
        if (path.empty() && !found) { SKIP("no " << word << " sparse library; " << variable << " names one"); }
        REQUIRE(found);
    }
};

constexpr Vendor kMkl{.word = "mkl", .variable = "BLASIUS_TEST_MKL_LIB"};
constexpr Vendor kAocl{.word = "aocl", .variable = "BLASIUS_TEST_AOCL_SPARSE_LIB"};

/** @brief Fewer than kShapes: the vendor libraries start their threads for every call. */
constexpr std::array<std::pair<std::size_t, std::size_t>, 3> kVendorShapes{
    {{17, 9}, {5, 1}, {40, 60}},
};

/** @brief Whether op(A) on the CSC matrix @p t conjugates without an operation of the transposed view that does. */
template <class T>
bool conjugatesInPlace(const Traits& t, blasius_sparse_op op) {
    return is_complex<T> && op == BLASIUS_SPARSE_CONJ_TRANS &&
        (t.kind == BLASIUS_SPARSE_KIND_GENERAL || t.kind == BLASIUS_SPARSE_KIND_TRIANGULAR);
}

/** @brief Whether a vendor runs a call. oneMKL's own answer for BSR decides some, and is not repeated here. */
enum class Runs : std::uint8_t { yes, no, either };

/** @brief @p gap as Runs. */
constexpr Runs unless(bool gap) { return gap ? Runs::no : Runs::yes; }

/** @brief Whether oneMKL takes a matrix without repeated entries. */
bool mklTakes(const Traits& t) { return t.format != BLASIUS_SPARSE_FORMAT_BSR || t.blocks.rows == t.blocks.cols; }

/** @brief The calls oneMKL runs; the rest it leaves to the Baseline provider. */
template <class T>
Runs mklRuns(const Traits& t, const Call& call) {
    const bool solve = call.task == BLASIUS_SPARSE_TASK_TRSV || call.task == BLASIUS_SPARSE_TASK_TRSM;
    const bool vector = call.task == BLASIUS_SPARSE_TASK_SPMV || call.task == BLASIUS_SPARSE_TASK_TRSV;
    if (solve && !t.ordered) { return Runs::no; }
    if (t.format == BLASIUS_SPARSE_FORMAT_BSR) { return call.task == BLASIUS_SPARSE_TASK_SPMV ? Runs::yes : Runs::either; }
    const bool own_layout = (call.layout == BLASIUS_SPARSE_ROW_MAJOR) == (t.base == 0);
    if (t.format == BLASIUS_SPARSE_FORMAT_COO) { return unless(!vector && (!own_layout || (!solve && t.base == 1))); }
    if (t.format == BLASIUS_SPARSE_FORMAT_CSC && conjugatesInPlace<T>(t, call.op)) {
        return unless(vector ? !solve && t.kind == BLASIUS_SPARSE_KIND_TRIANGULAR : !own_layout);
    }
    return Runs::yes;
}

/** @brief Whether the transposed view leaves the product or the sum @p call of two general CSR or CSC matrices without an operation. */
template <class T>
bool conjugatesInPlace(const Traits& a, const Traits& b, const PairCall& call) {
    const bool csc_a = a.format == BLASIUS_SPARSE_FORMAT_CSC;
    const bool csc_b = b.format == BLASIUS_SPARSE_FORMAT_CSC;
    // The rows of a sum are those of B's arrays, so A's are the other way round when only one is CSC.
    if (call.adds) { return csc_a != csc_b && conjugatesInPlace<T>(a, call.op_a); }
    return (csc_a && conjugatesInPlace<T>(a, call.op_a)) || (csc_b && conjugatesInPlace<T>(b, call.op_b));
}

/** @brief Whether @p a and @p b are general and stored by rows or columns, not in blocks. */
bool generalLines(const Traits& a, const Traits& b) {
    const auto lines = [](const Traits& t) {
        return t.kind == BLASIUS_SPARSE_KIND_GENERAL && (t.format == BLASIUS_SPARSE_FORMAT_CSR || t.format == BLASIUS_SPARSE_FORMAT_CSC);
    };
    return lines(a) && lines(b);
}

/** @brief The products and sums oneMKL runs. */
template <class T>
bool mklMultiplies(const Traits& a, const Traits& b, const PairCall& call) {
    if (generalLines(a, b)) { return !conjugatesInPlace<T>(a, b, call); }
    const auto square = [](const Traits& t) {
        return t.kind == BLASIUS_SPARSE_KIND_GENERAL && t.format == BLASIUS_SPARSE_FORMAT_BSR && t.blocks.rows == t.blocks.cols;
    };
    return square(a) && square(b) && a.blocks.rows == b.blocks.rows && a.blocks.layout == b.blocks.layout;
}

/** @brief The products and sums AOCL-Sparse runs. */
template <class T>
bool aoclMultiplies(const Traits& a, const Traits& b, const PairCall& call) {
    return generalLines(a, b) && !conjugatesInPlace<T>(a, b, call);
}

/** @brief Whether AOCL-Sparse takes a matrix without repeated entries. */
bool aoclTakes(const Traits& t) {
    if (t.format != BLASIUS_SPARSE_FORMAT_BSR) { return t.format != BLASIUS_SPARSE_FORMAT_COO; }
    return t.kind == BLASIUS_SPARSE_KIND_GENERAL && t.blocks.rows == t.blocks.cols && t.blocks.layout == BLASIUS_SPARSE_COL_MAJOR;
}

/** @brief The calls AOCL-Sparse runs on a matrix that is not optimised; the rest it leaves to the Baseline provider. */
template <class T>
Runs aoclRuns(const Traits& t, const Call& call) {
    if (t.format == BLASIUS_SPARSE_FORMAT_BSR) {
        return unless(call.task != BLASIUS_SPARSE_TASK_SPMV || call.op != BLASIUS_SPARSE_NO_TRANS);
    }
    const bool csc = t.format == BLASIUS_SPARSE_FORMAT_CSC;
    const bool triangular = t.kind == BLASIUS_SPARSE_KIND_TRIANGULAR;
    if (call.task == BLASIUS_SPARSE_TASK_SPMM) { return unless(triangular || (csc && conjugatesInPlace<T>(t, call.op))); }
    if (call.task != BLASIUS_SPARSE_TASK_SPMV) { return Runs::yes; }
    if (csc && conjugatesInPlace<T>(t, call.op)) { return Runs::no; }
    if (!std::is_same_v<T, double> || !triangular || t.diag != BLASIUS_SPARSE_DIAG_UNIT) { return Runs::yes; }
    return unless(csc ? t.fill == BLASIUS_SPARSE_FILL_LOWER && call.op != BLASIUS_SPARSE_NO_TRANS
                      : t.fill == BLASIUS_SPARSE_FILL_UPPER && call.op == BLASIUS_SPARSE_NO_TRANS);
}

/** @brief @p t as the providers see it: blocks of one entry are entries. */
Traits asServed(Traits t) {
    if (t.format == BLASIUS_SPARSE_FORMAT_BSR && t.blocks.size() == 1) { t.format = BLASIUS_SPARSE_FORMAT_CSR; }
    return t;
}

/** @brief Every matrix without repeated entries, in order and not. */
std::vector<Traits> vendorMatrices() {
    auto all = everyMatrix(false);
    for (std::size_t k = 0, n = all.size(); k < n; ++k) {
        all.push_back(all[k]);
        all.back().ordered = true;
    }
    return all;
}

/** @brief Every operation on @p mat, over @p a's arrays, one after the other. */
template <class M, class Observer = decltype(kNoObserver)>
auto everything(const M& a, const blasius_sparse_mat* mat, const Observer& observe = {}) {
    auto all = products(a, mat, observe);
    if (a.traits.kind == BLASIUS_SPARSE_KIND_TRIANGULAR) {
        const auto s = solves(a, mat, observe);
        all.append(s.got, s.want);
    }
    return all;
}

/**
 * @brief Every operation on every matrix at one width: right, the same as the reference provider's,
 *        and run by the vendor where @p runs says so.
 */
template <class T, class Offset, class Runner>
void checkVendor(const Vendor& vendor, bool (*takes)(const Traits&), const Runner& runs) {
    auto& slots = SparseSlots::instance();
    constexpr auto kWidth = std::is_same_v<Offset, int> ? LP64 : ILP64;
    for (const auto& traits : vendorMatrices()) {
        const bool general = traits.kind == BLASIUS_SPARSE_KIND_GENERAL;
        const auto served = asServed(traits);
        const bool taken = takes(served);
        for (const auto& [m, n] : kVendorShapes) {
            CAPTURE(traits.text(), m, n);
            Stored<T, Offset> a(m, general ? n : m, 6, traits);
            auto* mat = a.create();
            REQUIRE(std::string_view{blasius_sparse_matrix_provider_name(mat)} == (taken ? vendor.word : "reference"));
            const auto ran = [&](const Call& call) {
                const std::string_view by = blasius_sparse_matrix_last_provider_name(mat);
                const auto expected = taken ? runs(served, call) : Runs::no;
                if (expected == Runs::either || by == (expected == Runs::yes ? vendor.word : "reference")) { return; }
                FAIL_CHECK("task " << static_cast<int>(call.task) << " op " << static_cast<int>(call.op) << " layout "
                                   << static_cast<int>(call.layout) << " ran on " << by);
            };
            const auto got = everything(a, mat, ran);
            CHECK(got.error() < kTolerance<T>);

            const auto active = std::string{blasius_sparse_provider_name(kWidth == LP64 ? BLASIUS_WIDTH_LP64 : BLASIUS_WIDTH_ILP64)};
            REQUIRE(active == vendor.word);
            const auto path = slots.active(kWidth)->library_path;
            REQUIRE(slots.swap(kWidth, "reference").has_value());
            auto* reference = a.create();
            REQUIRE(slots.swap(kWidth, vendor.word, path).has_value());
            CHECK(maxDiff(got.got, everything(a, reference).got) < kTolerance<T>);
            REQUIRE(blasius_sparse_destroy(reference) == BLASIUS_SPARSE_OK);

            // Prepared for every operation, and with new values after that.
            for (const bool solve : {false, true}) {
                if (solve && traits.kind != BLASIUS_SPARSE_KIND_TRIANGULAR) { continue; }
                for (const auto& hint : everyHint(solve)) {
                    REQUIRE(blasius_sparse_optimize(mat, &hint) == BLASIUS_SPARSE_OK);
                }
            }
            CHECK(everything(a, mat).error() < kTolerance<T>);
            const auto before = a.values;
            a.changeValues();
            const auto changed = a.values;
            REQUIRE(changed != before);
            REQUIRE(blasius_sparse_values_changed(mat) == BLASIUS_SPARSE_OK);
            CHECK(everything(a, mat).error() < kTolerance<T>);
            CHECK(a.values == changed); // the caller's array is the caller's

            CHECK(conversions(a, mat).error() < kTolerance<T>); // it changes the values again
            const bool converts = taken && (served.format != BLASIUS_SPARSE_FORMAT_BSR || &vendor == &kMkl);
            CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(mat)} == (converts ? vendor.word : "reference"));
            REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
        }
    }
}

/**
 * @brief Every product and sum at one width: right, in order, and run by the vendor exactly where
 *        @p multiplies says so.
 */
template <class T, class Offset, class Runner>
void checkProducts(const Vendor& vendor, const Runner& multiplies) {
    for (const auto& [ta, tb] : pairsOf(vendorMatrices())) {
        const auto a = asServed(ta);
        const auto b = asServed(tb);
        const auto ran = [&](const PairCall& call, const auto* mat_a, const auto* mat_b) {
            const std::string_view by = blasius_sparse_matrix_last_provider_name(mat_a);
            CHECK(by == blasius_sparse_matrix_last_provider_name(mat_b));
            CHECK(by == (multiplies(a, b, call) ? vendor.word : "reference"));
        };
        CAPTURE(ta.text(), tb.text());
        CHECK(pairOutputs<Stored<T, Offset>>(ta, tb, ran).error() < kTolerance<T>);
    }

    // Operands and results without entries, and without rows. Which provider runs them makes no difference.
    using M = Stored<T, Offset>;
    for (const auto format : {BLASIUS_SPARSE_FORMAT_CSR, BLASIUS_SPARSE_FORMAT_CSC}) {
        const Traits traits{.format = format, .duplicates = false};
        for (const std::size_t n : {0, 4}) {
            CAPTURE(traits.text(), n);
            M one(4, 4, 1, traits); // whose square is empty
            one.entries = {
                {0, 1, T(2)},
            };
            one.build();
            M none(n, 4, 1, traits);
            none.entries.clear();
            none.build();
            auto* a = none.create();
            auto* b = one.create();
            CHECK(spgemmOutputs(none, a, BLASIUS_SPARSE_NO_TRANS, one, b, BLASIUS_SPARSE_NO_TRANS).error() == 0.0);
            CHECK(spgemmOutputs(none, a, BLASIUS_SPARSE_TRANS, none, a, BLASIUS_SPARSE_NO_TRANS).error() == 0.0);
            CHECK(spgemmOutputs(one, b, BLASIUS_SPARSE_NO_TRANS, one, b, BLASIUS_SPARSE_NO_TRANS).error() == 0.0);
            CHECK(addOutputs(BLASIUS_SPARSE_NO_TRANS, T(2), none, a, none, a).error() == 0.0);
            if (n == 4) { CHECK(addOutputs(BLASIUS_SPARSE_TRANS, T(2), one, b, none, a).error() == 0.0); }
            REQUIRE(blasius_sparse_destroy(a) == BLASIUS_SPARSE_OK);
            REQUIRE(blasius_sparse_destroy(b) == BLASIUS_SPARSE_OK);
        }
    }
}

/** @brief A vendor declines a matrix with repeated entries, which the reference provider then serves. */
template <class T, class Offset>
void checkRepeated(const Vendor& vendor) {
    for (const auto& traits : everyMatrix(true)) {
        CAPTURE(vendor.word, traits.text());
        const Stored<T, Offset> a(60, 60, 60, traits);
        auto* mat = a.create();
        CHECK(std::string_view{blasius_sparse_matrix_provider_name(mat)} == "reference");
        CHECK(everything(a, mat).error() < kTolerance<T>);
        REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    }
}

/** @brief CSC times a dense matrix, which the transposed view serves: run by the vendor and no Gap logged. */
template <class T, class Offset>
void checkTransposedView(const Vendor& vendor) {
    const GapLog log;
    for (const int base : {0, 1}) {
        for (const auto& traits : everyKind(BLASIUS_SPARSE_FORMAT_CSC, base, false)) {
            if (traits.kind == BLASIUS_SPARSE_KIND_TRIANGULAR || conjugatesInPlace<T>(traits, BLASIUS_SPARSE_CONJ_TRANS)) { continue; }
            CAPTURE(traits.text());
            const Stored<T, Offset> a(17, traits.kind == BLASIUS_SPARSE_KIND_GENERAL ? 9 : 17, 6, traits);
            auto* mat = a.create();
            const auto by_vendor = [&](const Call& /*call*/) {
                CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(mat)} == vendor.word);
            };
            CHECK(spmmOutputs(a, mat, scalar<T>(-1.5, 0.75), T{}, by_vendor).error() < kTolerance<T>);
            REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
        }
    }
    CHECK(log.records().empty());

    // The complex A^H of a general matrix has no exact operation on the view. Another provider may run it, but it is right.
    if constexpr (is_complex<T>) {
        const Stored<T, Offset> a(17, 9, 6, {.format = BLASIUS_SPARSE_FORMAT_CSC, .duplicates = false});
        auto* mat = a.create();
        const auto who = [&](const Call& call) {
            const bool gap = call.op == BLASIUS_SPARSE_CONJ_TRANS &&
                (std::string_view{vendor.word} == kAocl.word ||
                 call.layout == BLASIUS_SPARSE_COL_MAJOR); // oneMKL runs it by rows on its own handle
            CHECK(std::string_view{blasius_sparse_matrix_last_provider_name(mat)} == (gap ? "reference" : vendor.word));
        };
        CHECK(spmmOutputs(a, mat, scalar<T>(-1.5, 0.75), T(1), who).error() < kTolerance<T>);
        REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    }
}

/** @brief No columns to multiply or solve is no work, as on the reference provider. */
template <class T, class Offset>
void checkNoColumns(const Vendor& vendor) {
    const Stored<T, Offset> a(
        9, 9, 3, {.kind = BLASIUS_SPARSE_KIND_TRIANGULAR, .fill = BLASIUS_SPARSE_FILL_LOWER, .duplicates = false, .ordered = true});
    auto* mat = a.create();
    REQUIRE(std::string_view{blasius_sparse_matrix_provider_name(mat)} == vendor.word);
    const T b(1);
    T c(-1);
    CHECK(spmm(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, T(1), mat, &b, 0, 1, T{}, &c, 1) == BLASIUS_SPARSE_OK);
    CHECK(trsm(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, T(1), mat, &b, 0, 1, &c, 1) == BLASIUS_SPARSE_OK);
    CHECK(c == T(-1));
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
}

/** @brief The cases that need one matrix or a few. */
template <class T, class Offset>
void checkCorners(const Vendor& vendor) {
    checkTransposedView<T, Offset>(vendor);
    checkNoColumns<T, Offset>(vendor);
}

} // namespace

TEMPLATE_TEST_CASE("oneMKL matches the reference provider for every format and operation", "[sparse][system][mkl]", float, double, C, Z) {
    kMkl.use();
    SECTION("LP64") { checkVendor<TestType, int>(kMkl, &mklTakes, &mklRuns<TestType>); }
    SECTION("ILP64") { checkVendor<TestType, blasius_int64>(kMkl, &mklTakes, &mklRuns<TestType>); }
    SECTION("products and sums, LP64") { checkProducts<TestType, int>(kMkl, &mklMultiplies<TestType>); }
    SECTION("products and sums, ILP64") { checkProducts<TestType, blasius_int64>(kMkl, &mklMultiplies<TestType>); }
    SECTION("the transposed view, and no columns") {
        checkCorners<TestType, int>(kMkl);
        checkCorners<TestType, blasius_int64>(kMkl);
    }
    SECTION("repeated entries") {
        checkRepeated<TestType, int>(kMkl);
        checkRepeated<TestType, blasius_int64>(kMkl);
    }
}

TEMPLATE_TEST_CASE("AOCL-Sparse matches the reference provider for every format and operation", "[sparse][system][aocl]", float, double, C,
                   Z) {
    kAocl.use();
    // One library has one width; matrices of the other are declined.
    const Stored<TestType, int> probe(3, 3, 2, {.duplicates = false});
    auto* mat = probe.create();
    const bool lp64 = std::string_view{blasius_sparse_matrix_provider_name(mat)} == kAocl.word;
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);
    const Stored<TestType, blasius_int64> probe64(3, 3, 2, {.duplicates = false});
    mat = probe64.create();
    CHECK(std::string_view{blasius_sparse_matrix_provider_name(mat)} == (lp64 ? "reference" : kAocl.word));
    REQUIRE(blasius_sparse_destroy(mat) == BLASIUS_SPARSE_OK);

    SECTION("every matrix") {
        if (lp64) {
            checkVendor<TestType, int>(kAocl, &aoclTakes, &aoclRuns<TestType>);
        } else {
            checkVendor<TestType, blasius_int64>(kAocl, &aoclTakes, &aoclRuns<TestType>);
        }
    }
    SECTION("products and sums") {
        if (lp64) {
            checkProducts<TestType, int>(kAocl, &aoclMultiplies<TestType>);
        } else {
            checkProducts<TestType, blasius_int64>(kAocl, &aoclMultiplies<TestType>);
        }
    }
    SECTION("the transposed view, and no columns") {
        if (lp64) {
            checkCorners<TestType, int>(kAocl);
        } else {
            checkCorners<TestType, blasius_int64>(kAocl);
        }
    }
    SECTION("repeated entries") {
        checkRepeated<TestType, int>(kAocl);
        checkRepeated<TestType, blasius_int64>(kAocl);
    }
}

TEMPLATE_TEST_CASE("A CSC matrix is a CSR one over the same arrays", "[sparse][correctness][view]", float, double, C, Z) {
    // Every operation that transposedOp() names, run by the reference provider on the view alone.
    using sparse::Kind;
    using sparse::Op;
    auto& provider = sparse::referenceProvider();
    const auto check = [&]<class Offset>(std::type_identity<Offset> /*type*/) {
        for (const int base : {0, 1}) {
            for (const auto& traits : everyKind(BLASIUS_SPARSE_FORMAT_CSC, base, true)) {
                const bool general = traits.kind == BLASIUS_SPARSE_KIND_GENERAL;
                const Stored<TestType, Offset> a(17, general ? 9 : 17, 6, traits);
                const auto d = a.desc();
                const sparse::MatrixView csc{
                    .rows = d.rows,
                    .cols = d.cols,
                    .nnz = d.nnz,
                    .offsets = d.offsets,
                    .indices = d.indices,
                    .values = d.values,
                    .dtype = d.dtype,
                    .width = std::is_same_v<Offset, int> ? LP64 : ILP64,
                    .index_width = std::is_same_v<Offset, int> ? LP64 : ILP64,
                    .format = d.format,
                    .base = d.index_base,
                    .kind = d.kind,
                    .fill = d.fill,
                    .diag = d.diag,
                };
                const auto view = sparse::transposedView(csc);
                CHECK(view.format == sparse::Format::csr);
                CHECK((view.offsets == csc.offsets && view.indices == csc.indices && view.values == csc.values)); // no copy
                CHECK((view.rows == csc.cols && view.cols == csc.rows));
                for (const auto op : kOps) {
                    CAPTURE(traits.text(), static_cast<int>(op));
                    const auto on_view = sparse::transposedOp(csc, op);
                    REQUIRE(on_view.has_value() == !conjugatesInPlace<TestType>(traits, op));
                    if (!on_view) { continue; }
                    const bool t = op != BLASIUS_SPARSE_NO_TRANS;
                    const std::size_t rows = t ? a.cols : a.rows;
                    const std::size_t cols = t ? a.rows : a.cols;
                    const auto dense = a.dense(op);
                    const auto x = generated<TestType>(cols);
                    std::vector<TestType> want(rows);
                    for (std::size_t i = 0; i < rows; ++i) {
                        for (std::size_t j = 0; j < cols; ++j) {
                            want[i] += dense[(i * cols) + j] * x[j];
                        }
                    }
                    const TestType one(1);
                    const TestType zero{};
                    std::vector<TestType> y(rows, unread<TestType>());
                    REQUIRE(ok(provider.spmv(*on_view, &one, view, nullptr, x.data(), &zero, y.data())));
                    CHECK(maxDiff(y, want) < kTolerance<TestType>);
                    if (view.kind != Kind::triangular) { continue; }
                    std::vector<TestType> solution(rows, unread<TestType>());
                    REQUIRE(ok(provider.trsv(*on_view, &one, view, nullptr, want.data(), solution.data())));
                    CHECK(maxDiff(solution, x) < kTolerance<TestType>);
                }
            }
        }
    };
    check(std::type_identity<int>{});
    check(std::type_identity<blasius_int64>{});
}
