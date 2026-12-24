// SPDX-License-Identifier: Apache-2.0
/**
 * @file consumer_all.cpp
 * @brief A Consumer translation unit that uses every function of the C++ wrapper.
 *
 * consumer_check.cmake builds it with -fno-exceptions under each compiler and
 * standard, links it against libblasius alone, checks with nm that it
 * references nothing in libblasius but exported C functions, and runs it.
 *
 * Defines: SWAP_PROVIDER_A (fixture path), EXPECT_STD_EXPECTED (0 or 1: which
 * blasius::expected this standard library gives), HAVE_BASELINE (0 or 1:
 * whether libblasius has its Shipped baseline, which the ILP64 LAPACKE calls
 * run on).
 */
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <type_traits>
#include <utility>

#include "blasius/blasius.hpp"

#if !defined(SWAP_PROVIDER_A) || !defined(EXPECT_STD_EXPECTED) || !defined(HAVE_BASELINE)
#error "SWAP_PROVIDER_A, EXPECT_STD_EXPECTED and HAVE_BASELINE are required"
#endif

// C++20 gives BLASius's own expected, C++23 (with the library support) std::expected.
static_assert(BLASIUS_HAS_STD_EXPECTED == EXPECT_STD_EXPECTED);
#if BLASIUS_HAS_STD_EXPECTED
static_assert(std::is_same_v<blasius::expected<int, blasius::status>, std::expected<int, blasius::status>>);
static_assert(std::is_same_v<blasius::status, blasius::std_expected::status>);
#else
static_assert(std::is_same_v<blasius::expected<int, blasius::status>, blasius::own_expected::expected<int, blasius::status>>);
static_assert(std::is_same_v<blasius::status, blasius::own_expected::status>);
#endif

static_assert(!std::is_copy_constructible_v<blasius::sparse_mat> && std::is_nothrow_move_constructible_v<blasius::sparse_mat>);

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "consumer_all: %s\n", what);
        ++failures;
    }
}

template <class R>
void ok(const R& r, const char* what) {
    expect(r.has_value(), what);
}

using ddot_t = double(int, const double*, int, const double*, int);

} // namespace

int main() {
    setenv("BLASIUS_CONFIG", "", 1);
    const blasius::provider_spec a{.path = SWAP_PROVIDER_A, .prefix = "fx_", .suffix = ""};
    const blasius::provider_spec reference{.name = "reference"};
    const std::array<std::string_view, 1> words{"openblas"};

    // Configuration, both tiers, before first use.
    (void)blasius::set_config_file("/nonexistent/blasius.toml"); // replaced by the text below
    ok(blasius::set_config_text("threads = 1\n"), "set_config_text");
    ok(blasius::default_provider(blasius::dense_lp64, a), "default_provider");
    ok(blasius::set_provider(blasius::dense_lp64, a), "set_provider");
    ok(blasius::default_baseline(blasius::sparse_ilp64, reference), "default_baseline");
    ok(blasius::set_baseline(blasius::sparse_ilp64, reference), "set_baseline");
    ok(blasius::default_auto_order(blasius::sparse_lp64, words), "default_auto_order");
    ok(blasius::set_auto_order(blasius::sparse_lp64, words), "set_auto_order");
    ok(blasius::default_threads(1), "default_threads");
    ok(blasius::set_threads(2), "set_threads");
    ok(blasius::default_on_missing(blasius::on_missing::baseline), "default_on_missing");
    ok(blasius::set_on_missing(blasius::on_missing::baseline), "set_on_missing");
    ok(blasius::default_sparse_on_missing(blasius::sparse_on_missing::baseline), "default_sparse_on_missing");
    ok(blasius::set_sparse_on_missing(blasius::sparse_on_missing::baseline), "set_sparse_on_missing");
    ok(blasius::default_fortran_unserved(blasius::fortran_unserved::info), "default_fortran_unserved");
    ok(blasius::set_fortran_unserved(blasius::fortran_unserved::info), "set_fortran_unserved");
    ok(blasius::default_nancheck(blasius::nancheck::on), "default_nancheck");
    ok(blasius::set_nancheck(blasius::nancheck::on), "set_nancheck");
    ok(blasius::default_row_major(blasius::row_major::exact), "default_row_major");
    ok(blasius::set_row_major(blasius::row_major::exact), "set_row_major");
    ok(blasius::default_load(blasius::load::lazy), "default_load");
    ok(blasius::set_load(blasius::load::lazy), "set_load");
    ok(blasius::default_log("warning"), "default_log");
    ok(blasius::set_log("warning"), "set_log");
    ok(blasius::default_preload(blasius::preload::named | blasius::preload::global), "default_preload");
    ok(blasius::set_preload(blasius::preload::named & blasius::preload::named), "set_preload");

    // Spec text.
    char storage[64];
    const auto spec = blasius::provider_spec::parse("mkl,threading=serial", storage);
    ok(spec, "provider_spec::parse");
    const auto text =
        spec ? spec->to_string() : blasius::expected<std::string, blasius::status>(blasius::unexpect, blasius::status::bad_value);
    expect(text && *text == "mkl,threading=serial", "provider_spec::to_string");
    expect(blasius::status_string(blasius::status::shadowed) == "shadowed", "status_string");
    expect(blasius::lapack_info_is_blasius(std::int64_t{BLASIUS_LAPACK_INFO_UNSERVED}), "lapack_info_is_blasius");
    expect(blasius::lapack_info_status(BLASIUS_LAPACK_INFO_UNSERVED) == blasius::status::unserved, "lapack_info_status");
    const auto unserved = blasius::lapack_info_result(std::int32_t{BLASIUS_LAPACK_INFO_UNSERVED});
    expect(!unserved && unserved.error().kind == blasius::lapack_info_kind::unserved, "lapack_info_result unserved");
    expect(blasius::lapack_info_result(std::int64_t{3})->kind == blasius::lapack_info_kind::numerical, "lapack_info_result numerical");

    // Introspection, provenance, lookups, coverage, eager load.
    const auto loaded = blasius::load_all();
    // load_all opens the Baseline provider too, so a build without one says so.
    const auto opened = HAVE_BASELINE ? blasius::status::ok : blasius::status::library_not_found;
    expect(loaded && !loaded->empty() && (*loaded)[0].status == opened, "load_all");
    const auto info = blasius::get_slot_info(blasius::dense_lp64);
    expect(info && info->active && info->swap_count == 1, "get_slot_info");
    const auto prov = blasius::explain(blasius::field::provider, blasius::dense_lp64);
    expect(prov && prov->source == blasius::source::application && prov->shadowed.size() == 1, "explain");
    const double ones[3] = {1, 1, 1};
    const auto sym = blasius::lookup("cblas_ddot", blasius::width::lp64);
    expect(sym && sym->get() != nullptr && sym->as<ddot_t>()(3, ones, 1, ones, 1) == 3.0, "lookup");
    const auto typed = blasius::lookup<ddot_t>("cblas_ddot", blasius::width::lp64);
    expect(typed && (*typed)(3, ones, 1, ones, 1) == 3.0, "lookup<Sig>");
    expect(blasius::lookup_raw("fx_cblas_ddot", blasius::width::lp64).has_value(), "lookup_raw");
    expect(blasius::lookup_raw<ddot_t>("fx_cblas_ddot", blasius::width::lp64).has_value(), "lookup_raw<Sig>");
    expect(blasius::lookup_named(a, blasius::width::lp64, "cblas_ddot").has_value(), "lookup_named");
    expect(blasius::lookup_named<ddot_t>(a, blasius::width::lp64, "cblas_ddot").has_value(), "lookup_named<Sig>");
    const auto cov = blasius::get_coverage(blasius::dense_lp64);
    expect(cov && cov->routine_count > 0, "get_coverage");
    const auto route = blasius::get_route("cblas_ddot", blasius::width::lp64);
    expect(route && route->route == blasius::route::native, "get_route");
    const auto bypasses = blasius::get_bypasses(blasius::dense_lp64);
    expect(bypasses && bypasses->empty(), "get_bypasses");

    // Thread endpoint, version.
    ok(blasius::set_num_threads(2), "set_num_threads");
    expect(blasius::get_num_threads() == 2, "get_num_threads");
    expect(!blasius::version().empty(), "version");

    // Sparse, through the RAII handle.
    expect(blasius::sparse_provider_name(blasius::width::lp64) == "reference", "sparse_provider_name");
    expect(!blasius::sparse_status_string(blasius::sparse_status::invalid_arg).empty(), "sparse_status_string");
    const std::array<int, 3> rp{0, 1, 2};
    const std::array<int, 2> ci{0, 1};
    const std::array<blasius_int64, 3> rp64{0, 1, 2};
    const std::array<blasius_int64, 2> ci64{0, 1};
    const std::array<double, 2> vals{2, 3};
    const std::array<double, 2> x{1, 1};
    std::array<double, 2> y{};
    {
        auto m = blasius::sparse_create_csr(2, 2, rp, ci, vals);
        expect(m && *m && m->rows() == 2 && m->cols() == 2 && m->get() != nullptr && !m->provider_name().empty(), "sparse_create_csr");
        blasius::sparse_mat moved;
        if (m) { moved = *std::move(m); }
        ok(blasius::sparse_spmv(blasius::sparse_op::no_trans, 1.0, moved, x, 0.0, y), "sparse_spmv");
        expect(y[0] == 2 && y[1] == 3, "sparse_spmv result");
        ok(blasius::sparse_spmm(blasius::sparse_layout::row_major, blasius::sparse_op::trans, 1.0, moved, x, 1, 1, 0.0, y, 1),
           "sparse_spmm");
        auto m64 = blasius::sparse_create_csr(2, 2, rp64, ci64, vals);
        expect(m64.has_value(), "sparse_create_csr, 64-bit");

        expect(moved.last_provider_name() == "reference", "last_provider_name");
        ok(moved.values_changed(), "values_changed");
        blasius::sparse_hint hint{};
        hint.task = blasius::sparse_task::spmv;
        hint.expected_calls = 10;
        ok(moved.optimize(hint), "optimize");
        blasius::sparse_desc desc{};
        desc.dtype = blasius::sparse_dtype::d;
        desc.rows = 2;
        desc.cols = 2;
        desc.nnz = 2;
        desc.offsets = rp.data();
        desc.indices = ci.data();
        desc.values = vals.data();
        expect(blasius::sparse_create(desc).has_value(), "sparse_create");
        desc.kind = blasius::sparse_kind::triangular;
        desc.fill = blasius::sparse_fill::lower;
        const auto lower = blasius::sparse_create(desc);
        expect(lower.has_value(), "sparse_create, triangular");
        if (lower) {
            ok(blasius::sparse_trsv(blasius::sparse_op::no_trans, 6.0, *lower, x, y), "sparse_trsv");
            expect(y[0] == 3 && y[1] == 2, "sparse_trsv result");
            ok(blasius::sparse_trsm(blasius::sparse_layout::row_major, blasius::sparse_op::trans, 6.0, *lower, x, 1, 1, y, 1),
               "sparse_trsm");
            auto plan = blasius::sparse_convert_plan(blasius::sparse_op::no_trans, *lower, blasius::sparse_format::csc);
            expect(plan && *plan && plan->nnz() == 2 && plan->offsets_size() == 3, "sparse_convert_plan");
            std::array<int, 3> offsets{};
            std::array<int, 2> indices{};
            std::array<double, 2> values{};
            if (plan) { ok(plan->fill(offsets, indices, values), "sparse_plan::fill"); }
            expect(offsets == rp && indices == ci && values == vals, "sparse_plan::fill result");
            const auto bsr = blasius::sparse_convert_bsr_plan(blasius::sparse_op::no_trans, moved, 2, 2, blasius::sparse_layout::row_major);
            expect(bsr && bsr->nnz() == 1 && bsr->values_size() == 4, "sparse_convert_bsr_plan");
            const auto product = blasius::sparse_spgemm_plan(blasius::sparse_op::no_trans, moved, blasius::sparse_op::trans, moved);
            expect(product && product->nnz() == 2, "sparse_spgemm_plan");
            const auto sum = blasius::sparse_add_plan(blasius::sparse_op::no_trans, 2.0, moved, moved);
            expect(sum && sum->nnz() == 2, "sparse_add_plan");
        }
    }

    // The 64-bit pointer overloads, with the spelling int64_t is not. Dense
    // ILP64 runs on the Shipped baseline (HAVE_BASELINE).
    using other_int64 = std::conditional_t<std::is_same_v<blasius_int64, long>, long long, long>;
    double am[4] = {4, 3, 6, 3};
    double bm[2] = {10, 12};
    other_int64 ipiv[2] = {0, 0};
    double am2[4] = {4, 3, 6, 3};
    double bm2[2] = {10, 12};
    if (HAVE_BASELINE) {
        expect(LAPACKE_dgesv_64(101, 2, 1, am, 2, ipiv, bm, 1) == 0 && ipiv[0] == 2, "LAPACKE_dgesv_64 overload");
        expect(blasius_LAPACKE_dgesv_64(101, 2, 1, am2, 2, ipiv, bm2, 1) == 0, "blasius_LAPACKE_dgesv_64 overload");
    }

    std::printf("consumer_all (C++%ld, %s): %s\n", static_cast<long>(__cplusplus / 100 % 100),
                BLASIUS_HAS_STD_EXPECTED ? "std::expected" : "BLASius's own expected", failures == 0 ? "ok" : "FAILED");
    return failures == 0 ? 0 : 1;
}
