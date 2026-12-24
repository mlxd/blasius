// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_wrapper_sparse.cpp
 * @brief The RAII sparse handle of the C++ wrapper (blasius::sparse_mat) against the real
 *        libblasius and its built-in reference provider.
 *
 * Built with
 *
 * -fno-exceptions; run it under the asan preset too (LeakSanitizer then
 * reports any matrix a handle failed to free).
 *
 * The executable defines blasius_sparse_create, blasius_sparse_destroy and
 * the two products itself and forwards each to libblasius through
 * dlsym(RTLD_NEXT): the inline wrapper in this executable binds to these
 * definitions, so the test counts exactly the C calls the handle makes.
 */
#include <array>
#include <cmath>
#include <complex>
#include <dlfcn.h>
#include <type_traits>
#include <utility>

#include "wrapper_test.hpp"

namespace {

int g_created = 0;
int g_destroyed = 0;
int g_products = 0;

template <class Fn>
Fn* next(const char* name) {
    void* sym = dlsym(RTLD_NEXT, name);
    if (sym == nullptr) {
        std::fprintf(stderr, "dlsym(RTLD_NEXT, %s) failed\n", name);
        std::abort();
    }
    return reinterpret_cast<Fn*>(sym);
}

} // namespace

extern "C" {

blasius_sparse_status blasius_sparse_create(blasius_sparse_mat** mat, const blasius_sparse_desc* desc) {
    static auto* real = next<blasius_sparse_status(blasius_sparse_mat**, const blasius_sparse_desc*)>("blasius_sparse_create");
    const blasius_sparse_status st = real(mat, desc);
    g_created += st == BLASIUS_SPARSE_OK ? 1 : 0;
    return st;
}

blasius_sparse_status blasius_sparse_destroy(blasius_sparse_mat* mat) {
    static auto* real = next<blasius_sparse_status(blasius_sparse_mat*)>("blasius_sparse_destroy");
    g_destroyed += mat != nullptr ? 1 : 0;
    return real(mat);
}

blasius_sparse_status blasius_sparse_spmv_d(blasius_sparse_op op, double alpha, const blasius_sparse_mat* mat, const double* x, double beta,
                                            double* y) {
    static auto* real = next<blasius_sparse_status(blasius_sparse_op, double, const blasius_sparse_mat*, const double*, double, double*)>(
        "blasius_sparse_spmv_d");
    ++g_products;
    return real(op, alpha, mat, x, beta, y);
}

blasius_sparse_status blasius_sparse_spmm_d(blasius_sparse_layout layout, blasius_sparse_op op, double alpha, const blasius_sparse_mat* mat,
                                            const double* b, blasius_int64 ncols_b, blasius_int64 ldb, double beta, double* c,
                                            blasius_int64 ldc) {
    static auto* real =
        next<blasius_sparse_status(blasius_sparse_layout, blasius_sparse_op, double, const blasius_sparse_mat*, const double*,
                                   blasius_int64, blasius_int64, double, double*, blasius_int64)>("blasius_sparse_spmm_d");
    ++g_products;
    return real(layout, op, alpha, mat, b, ncols_b, ldb, beta, c, ldc);
}

} // extern "C"

namespace {

using blasius::sparse_layout;
using blasius::sparse_op;
using blasius::sparse_status;

int live() { return g_created - g_destroyed; }

/*  [ 1 0 2 ]
 *  [ 0 3 0 ]   zero-based CSR
 *  [ 4 0 5 ] */
constexpr std::array<int, 4> kRowPtr{0, 2, 3, 5};
constexpr std::array<int, 5> kColInd{0, 2, 1, 0, 2};
constexpr std::array<blasius_int64, 4> kRowPtr64{0, 2, 3, 5};
constexpr std::array<blasius_int64, 5> kColInd64{0, 2, 1, 0, 2};
constexpr std::array<double, 5> kValues{1, 2, 3, 4, 5};

blasius::sparse_mat make() {
    auto m = blasius::sparse_create_csr(3, 3, kRowPtr, kColInd, kValues);
    CHECK_OK(m);
    return *std::move(m);
}

bool near(double a, double b) { return std::fabs(a - b) < 1e-12; }

/**
 * @brief Every sparse overload of one datatype at one width, on a 2x3 matrix (small integers, so
 *        the results are exact): `[1 0 2; 0 3 0]`, each entry times (1 + i) where @p T is complex.
 */
template <class T, class Index>
void check_overloads(const std::array<Index, 3>& row_ptr, const std::array<Index, 3>& col_ind) {
    constexpr bool is_complex = !std::is_floating_point_v<T>;
    T unit(1);
    if constexpr (is_complex) { unit = T(1, 1); }
    const std::array<T, 3> values{unit, T(2) * unit, T(3) * unit};
    const auto m = blasius::sparse_create_csr(2, 3, row_ptr, col_ind, values);
    CHECK_OK(m);

    const std::array<T, 3> x{T(1), T(2), T(3)};
    std::array<T, 2> y{T(1), T(1)};
    CHECK_OK(blasius::sparse_spmv(sparse_op::no_trans, T(2), *m, x, T(3), y));
    CHECK(y[0] == T(14) * unit + T(3) && y[1] == T(12) * unit + T(3));

    // Only the conjugate transpose conjugates, and only where there is something to.
    T conjugate(1);
    if constexpr (is_complex) { conjugate = T(1, -1); }
    const std::array<T, 2> xt{T(1), T(2)};
    std::array<T, 3> yt{};
    CHECK_OK(blasius::sparse_spmm(sparse_layout::col_major, sparse_op::trans, T(1), *m, xt, 1, 2, T(0), yt, 3));
    CHECK(yt[0] == unit && yt[1] == T(6) * unit && yt[2] == T(2) * unit);
    CHECK_OK(blasius::sparse_spmm(sparse_layout::col_major, sparse_op::conj_trans, T(1), *m, xt, 1, 2, T(0), yt, 3));
    CHECK(yt[0] == conjugate && yt[1] == T(6) * conjugate && yt[2] == T(2) * conjugate);

    // The spans are checked for every datatype; another datatype than the matrix's is refused.
    CHECK_ERR(blasius::sparse_spmv(sparse_op::trans, T(1), *m, x, T(0), y), sparse_status::invalid_arg);
    using Other = std::conditional_t<std::is_same_v<T, float>, double, float>;
    const std::array<Other, 3> other_x{};
    std::array<Other, 2> other_y{};
    CHECK_ERR(blasius::sparse_spmv(sparse_op::no_trans, Other(1), *m, other_x, Other(0), other_y), sparse_status::type_mismatch);
}

/**
 * @brief The solves and the conversion of one datatype and pair of index types, on the lower triangle
 *        `[2 0; 1 4]` in CSR.
 */
template <class T, class Offset, class Index>
void check_solves_and_conversion() {
    const std::array<Offset, 3> row_ptr{0, 1, 3};
    const std::array<Index, 3> col_ind{0, 0, 1};
    std::array<T, 3> values{T(2), T(1), T(4)};
    blasius::sparse_desc d{};
    d.dtype = std::is_same_v<T, float>           ? blasius::sparse_dtype::s
        : std::is_same_v<T, double>              ? blasius::sparse_dtype::d
        : std::is_same_v<T, std::complex<float>> ? blasius::sparse_dtype::c
                                                 : blasius::sparse_dtype::z;
    d.offset_width = sizeof(Offset) == 8 ? blasius::width::ilp64 : blasius::width::lp64;
    d.index_width = sizeof(Index) == 8 ? blasius::width::ilp64 : blasius::width::lp64;
    d.kind = blasius::sparse_kind::triangular;
    d.fill = blasius::sparse_fill::lower;
    d.rows = d.cols = 2;
    d.nnz = 3;
    d.offsets = row_ptr.data();
    d.indices = col_ind.data();
    d.values = values.data();
    auto a = blasius::sparse_create(d);
    CHECK_OK(a);
    CHECK(a->dtype() == d.dtype && a->offset_width() == d.offset_width && a->index_width() == d.index_width);

    // [2 0; 1 4] x = 2 [4, 10] and its transpose.
    const std::array<T, 2> b{T(4), T(10)};
    std::array<T, 2> x{};
    CHECK_OK(blasius::sparse_trsv(sparse_op::no_trans, T(2), *a, b, x));
    CHECK(x[0] == T(4) && x[1] == T(4));
    CHECK_OK(blasius::sparse_trsm(sparse_layout::col_major, sparse_op::trans, T(2), *a, b, 1, 2, x, 2));
    CHECK(x[0] == T(1.5) && x[1] == T(5));
    CHECK_ERR(blasius::sparse_trsv(sparse_op::no_trans, T(1), *a, std::span<const T>(b).first(1), x), sparse_status::invalid_arg);
    CHECK_ERR(blasius::sparse_trsm(sparse_layout::row_major, sparse_op::no_trans, T(1), *a, b, 2, 2, x, 2), sparse_status::invalid_arg);

    // The transpose in CSC has the same arrays; in COO, each entry has its row.
    auto csc = blasius::sparse_convert_plan(sparse_op::trans, *a, blasius::sparse_format::csc);
    CHECK_OK(csc);
    CHECK(csc->nnz() == 3 && csc->offsets_size() == 3);
    std::array<Offset, 3> offsets{};
    std::array<Index, 3> indices{};
    std::array<T, 3> converted{};
    const auto moved = *std::move(a); // the plan follows the matrix, not its handle
    CHECK_OK(csc->fill(offsets, indices, converted));
    CHECK(offsets == row_ptr && indices == col_ind && converted == values);
    auto coo = blasius::sparse_convert_plan(sparse_op::trans, moved, blasius::sparse_format::coo);
    CHECK_OK(coo);
    CHECK(coo->nnz() == 3 && coo->offsets_size() == 3);
    CHECK_OK(coo->fill(offsets, indices, std::span<T>(converted)));
    CHECK((offsets == std::array<Offset, 3>{0, 0, 1} && indices == std::array<Index, 3>{0, 1, 1}));
    CHECK((converted == std::array<T, 3>{T(2), T(1), T(4)}));

    // Short arrays and other element types never reach the C call.
    CHECK_ERR(csc->fill(std::span<Offset>(offsets).first(2), indices, converted), sparse_status::invalid_arg);
    CHECK_ERR(csc->fill(offsets, std::span<Index>(indices).first(2), converted), sparse_status::invalid_arg);
    std::array<std::conditional_t<std::is_same_v<T, float>, double, float>, 3> other_values{};
    CHECK_ERR(csc->fill(offsets, indices, other_values), sparse_status::type_mismatch);
    std::array<std::conditional_t<sizeof(Index) == 8, int, blasius_int64>, 3> other_indices{};
    CHECK_ERR(csc->fill(offsets, other_indices, converted), sparse_status::type_mismatch);

    // The lower triangle in one block; the place it leaves out is zero.
    auto bsr = blasius::sparse_convert_bsr_plan(sparse_op::no_trans, moved, 2, 2, sparse_layout::col_major);
    CHECK_OK(bsr);
    CHECK(bsr->nnz() == 1 && bsr->offsets_size() == 2 && bsr->values_size() == 4);
    std::array<T, 4> block{};
    CHECK_OK(bsr->fill(std::span<Offset>(offsets).first(2), std::span<Index>(indices).first(1), block));
    CHECK((offsets[1] == 1 && indices[0] == 0 && block == std::array<T, 4>{T(2), T(1), T(0), T(4)}));
    CHECK_ERR(bsr->fill(offsets, indices, converted), sparse_status::invalid_arg); // three values

    // [2 0; 1 4] * [2 1; 0 4] and 2 * [2 1; 0 4] + [2 0; 1 4].
    std::array<Index, 4> full{};
    std::array<T, 4> result{};
    auto product = blasius::sparse_spgemm_plan(sparse_op::no_trans, moved, sparse_op::trans, moved);
    CHECK_OK(product);
    CHECK(product->nnz() == 4 && product->offsets_size() == 3 && product->values_size() == 4);
    CHECK_OK(product->fill(offsets, full, result));
    CHECK((offsets == std::array<Offset, 3>{0, 2, 4} && full == std::array<Index, 4>{0, 1, 0, 1}));
    CHECK((result == std::array<T, 4>{T(4), T(2), T(2), T(17)}));
    auto sum = blasius::sparse_add_plan(sparse_op::conj_trans, T(2), moved, moved);
    CHECK_OK(sum);
    CHECK(sum->nnz() == 4);
    CHECK_OK(sum->fill(offsets, full, result));
    CHECK((result == std::array<T, 4>{T(6), T(2), T(1), T(12)}));

    values[2] = T(0);
    CHECK_OK(const_cast<blasius::sparse_mat&>(moved).values_changed());
    CHECK_ERR(blasius::sparse_trsv(sparse_op::no_trans, T(1), moved, b, x), sparse_status::singular);
}

template <class T>
void check_solves_and_conversion() {
    check_solves_and_conversion<T, int, int>();
    check_solves_and_conversion<T, blasius_int64, blasius_int64>();
    check_solves_and_conversion<T, blasius_int64, int>();
}

} // namespace

int main() {
    wrapper_test::clean_environment();

    // Scope exit frees the matrix.
    {
        const auto m = make();
        CHECK(m && m.rows() == 3 && m.cols() == 3);
        CHECK(live() == 1);
        CHECK(m.provider_name() == "reference");
    }
    CHECK(live() == 0 && g_created == 1 && g_destroyed == 1);

    // Move construction hands the matrix over: one destroy, by the last owner.
    {
        auto a = make();
        const blasius_sparse_mat* raw = a.get();
        blasius::sparse_mat b(std::move(a));
        CHECK(!a && a.get() == nullptr && b.get() == raw); // NOLINT(bugprone-use-after-move): the moved-from state is specified
        CHECK(live() == 1);
    }
    CHECK(live() == 0 && g_destroyed == 2);

    // Move assignment frees the matrix it replaces, at once.
    {
        auto a = make();
        auto b = make();
        CHECK(live() == 2);
        b = std::move(a);
        CHECK(live() == 1 && g_destroyed == 3);
        b = blasius::sparse_mat{};
        CHECK(live() == 0 && g_destroyed == 4);
    }
    CHECK(live() == 0 && g_destroyed == 4);

    // Products through the handle: y = A x, C = A B.
    {
        const auto m = make();
        const std::array<double, 3> x{1, 2, 3};
        std::array<double, 3> y{};
        CHECK_OK(blasius::sparse_spmv(sparse_op::no_trans, 1.0, m, x, 0.0, y));
        CHECK(near(y[0], 7) && near(y[1], 6) && near(y[2], 19));
        CHECK_OK(blasius::sparse_spmv(sparse_op::trans, 1.0, m, x, 0.0, y));
        CHECK(near(y[0], 13) && near(y[1], 6) && near(y[2], 17));
        const std::array<double, 6> b{1, 2, 3, 4, 5, 6}; // row-major 3x2
        std::array<double, 6> c{};
        CHECK_OK(blasius::sparse_spmm(sparse_layout::row_major, sparse_op::no_trans, 1.0, m, b, 2, 2, 0.0, c, 2));
        CHECK(near(c[0], 11) && near(c[1], 14) && near(c[2], 9) && near(c[3], 12) && near(c[4], 29) && near(c[5], 38));

        // The same product, column-major.
        const std::array<double, 6> b_cols{1, 3, 5, 2, 4, 6};
        CHECK_OK(blasius::sparse_spmm(sparse_layout::col_major, sparse_op::conj_trans, 1.0, m, b_cols, 2, 3, 0.0, c, 3));
        CHECK(near(c[0], 21) && near(c[1], 9) && near(c[2], 27) && near(c[3], 26) && near(c[4], 12) && near(c[5], 34));
        CHECK(m.last_provider_name() == "reference");

        // Spans too short for the shape are refused before the C call.
        const std::array<double, 2> short_x{1, 2};
        CHECK_ERR(blasius::sparse_spmv(sparse_op::no_trans, 1.0, m, short_x, 0.0, y), sparse_status::invalid_arg);
        CHECK_ERR(
            blasius::sparse_spmm(sparse_layout::row_major, sparse_op::no_trans, 1.0, m, b, 2, 2, 0.0, std::span<double>(c).first(5), 2),
            sparse_status::invalid_arg);

        // An op that is not a member is refused by the C layer and touches no output.
        const auto bad_op = static_cast<blasius::sparse_op>(7);
        y.fill(-1.0);
        CHECK_ERR(blasius::sparse_spmv(bad_op, 1.0, m, x, 0.0, y), sparse_status::invalid_arg);
        CHECK(y[0] == -1.0 && y[1] == -1.0 && y[2] == -1.0);
        c.fill(-1.0);
        CHECK_ERR(blasius::sparse_spmm(sparse_layout::row_major, bad_op, 1.0, m, b, 2, 2, 0.0, c, 2), sparse_status::invalid_arg);
        CHECK(c[0] == -1.0 && c[5] == -1.0);
        CHECK(blasius::sparse_provider_name(static_cast<blasius::width>(-1)).empty());
    }
    CHECK(live() == 0);

    // A 2x3 matrix: every op other than no_trans is checked against the transposed shape, one
    // the wrapper does not know included. Spans that fit only the untransposed shape are then
    // refused before the C call.
    {
        auto wide = blasius::sparse_create_csr(2, 3, std::span<const int>(kRowPtr).first(3), std::span<const int>(kColInd).first(3),
                                               std::span<const double>(kValues).first(3));
        CHECK_OK(wide);
        const std::array<double, 3> in{1, 2, 3};
        std::array<double, 3> out{};
        CHECK_OK(blasius::sparse_spmv(sparse_op::no_trans, 1.0, *wide, in, 0.0, std::span<double>(out).first(2)));
        CHECK(near(out[0], 7) && near(out[1], 6));
        CHECK_OK(blasius::sparse_spmv(sparse_op::trans, 1.0, *wide, std::span<const double>(in).first(2), 0.0, out));
        CHECK(near(out[0], 1) && near(out[1], 6) && near(out[2], 2));

        const int products = g_products;
        for (const auto op : {sparse_op::trans, sparse_op::conj_trans, static_cast<blasius::sparse_op>(7)}) {
            CHECK_ERR(blasius::sparse_spmv(op, 1.0, *wide, in, 0.0, std::span<double>(out).first(2)), sparse_status::invalid_arg);
            CHECK_ERR(blasius::sparse_spmm(sparse_layout::row_major, op, 1.0, *wide, in, 1, 1, 0.0, std::span<double>(out).first(2), 1),
                      sparse_status::invalid_arg);
        }
        // One dense column of three entries: column-major needs its length as leading dimension.
        CHECK_ERR(blasius::sparse_spmm(sparse_layout::col_major, sparse_op::trans, 1.0, *wide, std::span<const double>(in).first(1), 1, 2,
                                       0.0, out, 3),
                  sparse_status::invalid_arg);
        CHECK(g_products == products);
        CHECK_OK(blasius::sparse_spmm(sparse_layout::col_major, sparse_op::trans, 1.0, *wide, std::span<const double>(in).first(2), 1, 2,
                                      0.0, out, 3));
        CHECK(near(out[0], 1) && near(out[1], 6) && near(out[2], 2));
    }
    CHECK(live() == 0);

    // The descriptor, changed values and hints.
    {
        auto values = kValues;
        blasius::sparse_desc d{};
        d.dtype = blasius::sparse_dtype::d;
        d.rows = 3;
        d.cols = 3;
        d.nnz = 5;
        d.offsets = kRowPtr.data();
        d.indices = kColInd.data();
        d.values = values.data();
        auto m = blasius::sparse_create(d);
        CHECK_OK(m);
        CHECK(m->rows() == 3 && m->cols() == 3 && m->last_provider_name().empty());
        const std::array<double, 3> x{1, 2, 3};
        std::array<double, 3> y{};
        blasius::sparse_hint h{};
        CHECK_ERR(m->optimize(h), sparse_status::invalid_arg); // no task
        h.task = blasius::sparse_task::spmv;
        h.expected_calls = 100;
        CHECK_OK(m->optimize(h));
        values[2] = 30;
        CHECK_OK(m->values_changed());
        CHECK_OK(blasius::sparse_spmv(sparse_op::no_trans, 1.0, *m, x, 0.0, y));
        CHECK(near(y[0], 7) && near(y[1], 60) && near(y[2], 19));
        CHECK(live() == 1);

        d.format = blasius::sparse_format::bsr;
        d.block_rows = d.block_cols = 2; // no divisor of 3
        d.block_layout = sparse_layout::row_major;
        CHECK_ERR(blasius::sparse_create(d), sparse_status::invalid_arg);
        CHECK_ERR(blasius::sparse_mat{}.values_changed(), sparse_status::invalid_arg);
    }
    CHECK(live() == 0);

    // A handle with no matrix: the C layer refuses it; destroying it is a no-op.
    {
        const blasius::sparse_mat empty;
        std::array<double, 3> y{};
        CHECK(!empty && empty.provider_name().empty());
        CHECK_ERR(blasius::sparse_spmv(sparse_op::no_trans, 1.0, empty, {}, 0.0, y), sparse_status::invalid_arg);
    }
    CHECK(live() == 0 && g_destroyed == 7);

    // Mismatched arrays never reach creation.
    const int created = g_created;
    CHECK_ERR(blasius::sparse_create_csr(3, 3, std::span<const int>(kRowPtr).first(3), kColInd, kValues), sparse_status::invalid_arg);
    CHECK_ERR(blasius::sparse_create_csr(3, 3, kRowPtr, std::span<const int>(kColInd).first(4), kValues), sparse_status::invalid_arg);
    CHECK_ERR(blasius::sparse_create_csr(-1, 3, kRowPtr, kColInd, kValues), sparse_status::invalid_arg);
    CHECK(g_created == created);

    // 64-bit indices.
    {
        auto m = blasius::sparse_create_csr(3, 3, kRowPtr64, kColInd64, kValues);
        CHECK_OK(m);
        const std::array<double, 3> x{1, 2, 3};
        std::array<double, 3> y{};
        CHECK_OK(blasius::sparse_spmv(sparse_op::no_trans, 2.0, *m, x, 0.0, y));
        CHECK(near(y[0], 14) && near(y[1], 12) && near(y[2], 38));
        CHECK(live() == 1);
    }
    CHECK(live() == 0);

    // Every datatype at both widths.
    {
        constexpr std::array<int, 3> rp{0, 2, 3};
        constexpr std::array<int, 3> ci{0, 2, 1};
        constexpr std::array<blasius_int64, 3> rp64{0, 2, 3};
        constexpr std::array<blasius_int64, 3> ci64{0, 2, 1};
        check_overloads<float>(rp, ci);
        check_overloads<double>(rp, ci);
        check_overloads<std::complex<float>>(rp, ci);
        check_overloads<std::complex<double>>(rp, ci);
        check_overloads<float>(rp64, ci64);
        check_overloads<double>(rp64, ci64);
        check_overloads<std::complex<float>>(rp64, ci64);
        check_overloads<std::complex<double>>(rp64, ci64);
    }
    CHECK(live() == 0);

    // Triangular solves and conversions, in every datatype and pair of index types.
    check_solves_and_conversion<float>();
    check_solves_and_conversion<double>();
    check_solves_and_conversion<std::complex<float>>();
    check_solves_and_conversion<std::complex<double>>();
    CHECK(live() == 0);
    {
        CHECK_ERR(blasius::sparse_convert_plan(sparse_op::no_trans, blasius::sparse_mat{}, blasius::sparse_format::csr),
                  sparse_status::invalid_arg);
        const auto m = make();
        CHECK_ERR(blasius::sparse_convert_plan(sparse_op::no_trans, m, blasius::sparse_format::bsr), sparse_status::invalid_arg);
        const blasius::sparse_mat no_matrix;
        CHECK_ERR(blasius::sparse_convert_bsr_plan(sparse_op::no_trans, m, 2, 1, sparse_layout::row_major), sparse_status::invalid_arg);
        CHECK_ERR(blasius::sparse_spgemm_plan(sparse_op::no_trans, m, sparse_op::no_trans, no_matrix), sparse_status::invalid_arg);
        CHECK_ERR(blasius::sparse_add_plan(sparse_op::no_trans, 1.0F, m, m), sparse_status::type_mismatch);
        blasius::sparse_plan none;
        std::array<int, 1> ints{};
        std::array<double, 1> doubles{};
        CHECK(!none && none.nnz() == 0 && none.offsets_size() == 0 && none.values_size() == 0);
        CHECK(!none.fill(ints, ints, doubles));
    }

    // Many handles: every one freed (LeakSanitizer checks the C side too).
    for (int i = 0; i < 1000; ++i) {
        const auto m = make();
        CHECK(live() == 1);
    }
    CHECK(live() == 0);
    std::printf("sparse_mat: %d created, %d destroyed\n", g_created, g_destroyed);
    return 0;
}
