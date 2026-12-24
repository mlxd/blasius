// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_wrapper_config.cpp
 * @brief The configuration half of the C++ wrapper against the real libblasius: the cases of
 *        tests/capi/test_config_c.c, written through blasius.hpp, with the same
 *        fixtures and the same expected results.
 *
 * Built with -fno-exceptions. Each case runs in its own process
 * (`test_wrapper_config <case>`): configuration resolves once per process.
 *
 * Fixtures: SWAP_PROVIDER_A and _B (prefix fx_, ILP64 suffix 64_), whose
 * cblas_ddot returns the tag (1 or 2) times the dot product.
 */
#include <array>
#include <thread>

#include "blasius_private.h"
#include "wrapper_test.hpp"

#ifndef SWAP_PROVIDER_A
#error "SWAP_PROVIDER_A / SWAP_PROVIDER_B must name the Swap fixture libraries"
#endif

namespace {

using blasius::field;
using blasius::shadow_reason;
using blasius::source;
using blasius::status;
using wrapper_test::contains;
using wrapper_test::eq;

std::string g_exe; // basename of this executable

constexpr double kOnes[3] = {1.0, 1.0, 1.0};

// Which fixture serves dense LP64 / ILP64: 1 (A), 2 (B), 0 (neither).
int lp64_tag() {
    const double r = cblas_ddot(3, kOnes, 1, kOnes, 1);
    return r == 3.0 ? 1 : r == 6.0 ? 2 : 0;
}

int ilp64_tag() {
    const double r = cblas_ddot_64(3, kOnes, 1, kOnes, 1);
    return r == 3.0 ? 1 : r == 6.0 ? 2 : 0;
}

blasius::provider_spec fixture(std::string_view path, bool ilp64) { return {.path = path, .prefix = "fx_", .suffix = ilp64 ? "64_" : ""}; }

blasius::provider_spec word(std::string_view name) { return {.name = name}; }

// The caller object is this executable.
bool is_me(const blasius::caller& c) { return c.object.has_value() && wrapper_test::base(*c.object) == g_exe && !c.file.has_value(); }

bool programmatic(source s) { return s == source::application || s == source::consumer_default; }

// `f` of `s` has `value` from `src`, and (for the programmatic tiers) this
// executable as its caller.
void expect_field(field f, blasius::slot s, std::string_view value, source src) {
    const auto p = blasius::explain(f, s);
    CHECK_OK(p);
    if (!eq(p->value, value) || p->source != src) {
        std::fprintf(stderr, "field %d slot %d: got '%s' from source %d, expected '%.*s' from %d\n", static_cast<int>(f),
                     static_cast<int>(s), wrapper_test::show(p->value), static_cast<int>(p->source), static_cast<int>(value.size()),
                     value.data(), static_cast<int>(src));
        std::exit(1);
    }
    if (programmatic(src)) {
        if (!is_me(p->caller)) {
            std::fprintf(stderr, "field %d: caller '%s', expected this executable '%s'\n", static_cast<int>(f),
                         wrapper_test::show(p->caller.object), g_exe.c_str());
            std::exit(1);
        }
        CHECK(!p->origin.has_value());
    }
}

const blasius::shadowed* find_shadowed(const blasius::provenance& p, source src, std::string_view value, shadow_reason reason) {
    for (const auto& s : p.shadowed) {
        if (s.source == src && eq(s.value, value) && s.reason == reason) { return &s; }
    }
    return nullptr;
}

void expect_shadowed(field f, blasius::slot s, source src, std::string_view value, shadow_reason reason) {
    const auto p = blasius::explain(f, s);
    CHECK_OK(p);
    const blasius::shadowed* sh = find_shadowed(*p, src, value, reason);
    if (sh == nullptr) {
        std::fprintf(stderr, "field %d slot %d: no shadowed request '%.*s' from source %d with reason %d among %zu\n", static_cast<int>(f),
                     static_cast<int>(s), static_cast<int>(value.size()), value.data(), static_cast<int>(src), static_cast<int>(reason),
                     p->shadowed.size());
        std::exit(1);
    }
    if (programmatic(src)) { CHECK(is_me(sh->caller)); }
    CHECK(sh->detail.has_value());
}

// ---- every field, both tiers -------------------------------------------

int case_fields() {
    for (const blasius::slot s : {blasius::dense_lp64, blasius::dense_ilp64, blasius::sparse_lp64, blasius::sparse_ilp64}) {
        const bool sparse = s == blasius::sparse_lp64 || s == blasius::sparse_ilp64;
        expect_field(field::baseline, s, sparse ? "reference" : "shipped-baseline", source::default_search);
        CHECK_OK(blasius::default_provider(s, word("openblas")));
        expect_field(field::provider, s, "openblas", source::consumer_default);
        CHECK_OK(blasius::set_provider(s, {.name = "mkl"}));
        expect_field(field::provider, s, "mkl", source::application);
        expect_shadowed(field::provider, s, source::consumer_default, "openblas", shadow_reason::lower_tier);

        CHECK_OK(blasius::default_baseline(s, {.name = "openblas", .threading = blasius::threading::serial}));
        expect_field(field::baseline, s, "openblas,threading=serial", source::consumer_default);
        CHECK_OK(blasius::set_baseline(s, fixture("/opt/blas/libmyblas.so", false)));
        expect_field(field::baseline, s, "/opt/blas/libmyblas.so,prefix=fx_,suffix=", source::application);
        expect_shadowed(field::baseline, s, source::consumer_default, "openblas,threading=serial", shadow_reason::lower_tier);

        const std::array<std::string_view, 2> corder{"aocl", "mkl"};
        const std::array<std::string_view, 1> aorder{"armpl"};
        CHECK_OK(blasius::default_auto_order(s, corder));
        expect_field(field::auto_order, s, "aocl,mkl", source::consumer_default);
        CHECK_OK(blasius::set_auto_order(s, aorder));
        expect_field(field::auto_order, s, "armpl", source::application);
        expect_shadowed(field::auto_order, s, source::consumer_default, "aocl,mkl", shadow_reason::lower_tier);
    }

    // _all reaches both widths: a word is fine there.
    CHECK_OK(blasius::default_provider(blasius::dense_all, word("aocl")));
    expect_shadowed(field::provider, blasius::dense_lp64, source::consumer_default, "aocl", shadow_reason::lower_tier);
    expect_shadowed(field::provider, blasius::dense_ilp64, source::consumer_default, "aocl", shadow_reason::lower_tier);

    // Process-wide fields. The slot argument is ignored for them.
    CHECK_OK(blasius::default_threads(2));
    expect_field(field::threads, blasius::dense_lp64, "2", source::consumer_default);
    CHECK_OK(blasius::set_threads(4));
    expect_field(field::threads, blasius::sparse_all, "4", source::application);
    expect_shadowed(field::threads, blasius::dense_lp64, source::consumer_default, "2", shadow_reason::lower_tier);

    CHECK_OK(blasius::default_on_missing(blasius::on_missing::abort));
    expect_field(field::on_missing, blasius::dense_lp64, "abort", source::consumer_default);
    CHECK_OK(blasius::set_on_missing(blasius::on_missing::baseline));
    expect_field(field::on_missing, blasius::dense_lp64, "baseline", source::application);
    expect_shadowed(field::on_missing, blasius::dense_lp64, source::consumer_default, "abort", shadow_reason::lower_tier);
    CHECK_OK(blasius::default_sparse_on_missing(blasius::sparse_on_missing::abort));
    expect_field(field::sparse_on_missing, blasius::dense_lp64, "abort", source::consumer_default);
    CHECK_OK(blasius::set_sparse_on_missing(blasius::sparse_on_missing::status));
    expect_field(field::sparse_on_missing, blasius::dense_lp64, "status", source::application);
    CHECK_OK(blasius::default_fortran_unserved(blasius::fortran_unserved::abort));
    expect_field(field::fortran_unserved, blasius::dense_lp64, "abort", source::consumer_default);
    CHECK_OK(blasius::set_fortran_unserved(blasius::fortran_unserved::info));
    expect_field(field::fortran_unserved, blasius::dense_lp64, "info", source::application);

    CHECK_OK(blasius::default_nancheck(blasius::nancheck::off));
    expect_field(field::nancheck, blasius::dense_lp64, "off", source::consumer_default);
    CHECK_OK(blasius::set_nancheck(blasius::nancheck::on));
    expect_field(field::nancheck, blasius::dense_lp64, "on", source::application);
    expect_shadowed(field::nancheck, blasius::dense_lp64, source::consumer_default, "off", shadow_reason::lower_tier);

    CHECK_OK(blasius::default_row_major(blasius::row_major::fast));
    expect_field(field::row_major, blasius::dense_lp64, "fast", source::consumer_default);
    CHECK_OK(blasius::set_row_major(blasius::row_major::exact));
    expect_field(field::row_major, blasius::dense_lp64, "exact", source::application);
    expect_shadowed(field::row_major, blasius::dense_lp64, source::consumer_default, "fast", shadow_reason::lower_tier);

    CHECK_OK(blasius::default_load(blasius::load::eager));
    expect_field(field::load, blasius::dense_lp64, "eager", source::consumer_default);
    CHECK_OK(blasius::set_load(blasius::load::lazy));
    expect_field(field::load, blasius::dense_lp64, "lazy", source::application);
    expect_shadowed(field::load, blasius::dense_lp64, source::consumer_default, "eager", shadow_reason::lower_tier);

    CHECK_OK(blasius::default_log("info"));
    expect_field(field::log, blasius::dense_lp64, "info", source::consumer_default);
    CHECK_OK(blasius::set_log("warning"));
    expect_field(field::log, blasius::dense_lp64, "warning", source::application);
    expect_shadowed(field::log, blasius::dense_lp64, source::consumer_default, "info", shadow_reason::lower_tier);

    CHECK_OK(blasius::default_preload(blasius::preload::named | blasius::preload::global));
    expect_field(field::preload, blasius::dense_lp64, "named,global", source::consumer_default);
    CHECK_OK(blasius::set_preload(blasius::preload::none));
    expect_field(field::preload, blasius::dense_lp64, "none", source::application);
    expect_shadowed(field::preload, blasius::dense_lp64, source::consumer_default, "named,global", shadow_reason::lower_tier);

    // adapter_pin_libs is a list of paths: unset reads "(none)".
    expect_field(field::adapter_pin_libs, blasius::dense_lp64, "(none)", source::default_search);
    {
        const std::array<std::string_view, 2> consumer_libs{"/opt/a/libpins_a.so", "/opt/b/libpins_b.so"};
        const std::array<std::string_view, 1> app_libs{"/opt/c/libpins_c.so"};
        CHECK_OK(blasius::default_adapter_pin_libs(consumer_libs));
        expect_field(field::adapter_pin_libs, blasius::dense_lp64, "/opt/a/libpins_a.so,/opt/b/libpins_b.so", source::consumer_default);
        CHECK_OK(blasius::set_adapter_pin_libs(app_libs));
        expect_field(field::adapter_pin_libs, blasius::dense_lp64, "/opt/c/libpins_c.so", source::application);
        expect_shadowed(field::adapter_pin_libs, blasius::dense_lp64, source::consumer_default, "/opt/a/libpins_a.so,/opt/b/libpins_b.so",
                        shadow_reason::lower_tier);
    }

    // default_width is text only: no setter, but explain reports it.
    expect_field(field::default_width, blasius::dense_lp64, "lp64", source::default_search);
    return 0;
}

// ---- Consumer defaults: conflict, and late ---------------------------------

int case_consumer() {
    CHECK_OK(blasius::default_threads(2));
    CHECK_OK(blasius::default_threads(2)); // the same again agrees
    CHECK_SUCCESS(blasius::default_threads(3), status::shadowed);
    expect_field(field::threads, blasius::dense_lp64, "2", source::consumer_default);
    expect_shadowed(field::threads, blasius::dense_lp64, source::consumer_default, "3", shadow_reason::conflict);

    const auto a = fixture(SWAP_PROVIDER_A, false);
    const auto b = fixture(SWAP_PROVIDER_B, false);
    CHECK_OK(blasius::default_provider(blasius::dense_lp64, a));
    CHECK_SUCCESS(blasius::default_provider(blasius::dense_lp64, b), status::shadowed);
    auto p = blasius::explain(field::provider, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(p->source == source::consumer_default && contains(p->value, "swap_provider_a"));
    CHECK(p->shadowed.size() == 1 && p->shadowed[0].reason == shadow_reason::conflict);
    CHECK(contains(p->shadowed[0].value, "swap_provider_b") && is_me(p->shadowed[0].caller));

    // First call: dense LP64 resolves to the first Consumer default.
    CHECK(lp64_tag() == 1);

    // After resolution a Consumer default never Swaps.
    CHECK_ERR(blasius::default_provider(blasius::dense_lp64, b), status::already_resolved);
    CHECK(lp64_tag() == 1);
    p = blasius::explain(field::provider, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(contains(p->value, "swap_provider_a"));
    int late = 0;
    for (const auto& s : p->shadowed) {
        late += s.reason == shadow_reason::late && s.source == source::consumer_default && contains(s.value, "swap_provider_b") &&
            is_me(s.caller);
    }
    CHECK(late == 1);

    // The process-wide fields resolved with the first Slot.
    CHECK_ERR(blasius::default_nancheck(blasius::nancheck::off), status::already_resolved);
    expect_shadowed(field::nancheck, blasius::dense_lp64, source::consumer_default, "off", shadow_reason::late);
    CHECK_ERR(blasius::default_threads(5), status::already_resolved);
    expect_field(field::threads, blasius::dense_lp64, "2", source::consumer_default);

    // A slot that has not resolved still takes Consumer defaults.
    CHECK_OK(blasius::default_baseline(blasius::dense_ilp64, b));

    // Any other Application override applies from then on.
    CHECK_OK(blasius::set_threads(1));
    expect_field(field::threads, blasius::dense_lp64, "1", source::application);
    CHECK_OK(blasius::set_nancheck(blasius::nancheck::off));
    expect_field(field::nancheck, blasius::dense_lp64, "off", source::application);
    return 0;
}

// ---- Swap through set_provider ------------------------------------------------

int case_swap() {
    auto a = fixture(SWAP_PROVIDER_A, false);
    a.omp = blasius::omp::intel;
    const auto b = fixture(SWAP_PROVIDER_B, false);

    // Before resolution: configuration.
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, a));
    CHECK(lp64_tag() == 1);

    // After: a Swap.
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, b));
    CHECK(lp64_tag() == 2);
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, a));
    CHECK(lp64_tag() == 1);
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, b));
    CHECK(lp64_tag() == 2);

    // A Swap to an unopenable path fails, and the old provider keeps serving
    // and stays the configured one.
    CHECK_ERR(blasius::set_provider(blasius::dense_lp64, fixture("/nonexistent/libblasius_no_such_provider.so", false)),
              status::library_not_found);
    CHECK(lp64_tag() == 2);
    auto p = blasius::explain(field::provider, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(contains(p->value, "swap_provider_b") && p->source == source::application);

    // A library that opens but does not respond.
    auto silent = fixture(SWAP_PROVIDER_A, false);
    silent.prefix = "nope_";
    CHECK_ERR(blasius::set_provider(blasius::dense_lp64, silent), status::symbol_not_found);
    CHECK(lp64_tag() == 2);

    // A prepare refusal: two providers each served by its own copy of an LLVM-family OpenMP
    // runtime. The second is refused with its own status, and the old provider serves.
    blasius::provider_spec omp_a;
    omp_a.path = OMP_PROVIDER_A;
    CHECK_OK(blasius::set_provider(blasius::dense_ilp64, omp_a));
    CHECK(cblas_ddot_64(3, kOnes, 1, kOnes, 1) == 11003.0);
    blasius::provider_spec omp_b;
    omp_b.path = OMP_PROVIDER_B;
    CHECK_ERR(blasius::set_provider(blasius::dense_ilp64, omp_b), status::refused_openmp_family);
    CHECK(cblas_ddot_64(3, kOnes, 1, kOnes, 1) == 11003.0);
    CHECK(lp64_tag() == 2);
    p = blasius::explain(field::provider, blasius::dense_ilp64);
    CHECK_OK(p);
    CHECK(contains(p->value, "provider_omp_a"));

    // provider = auto after resolution is a Swap to the best available
    // provider. With an empty auto_order (whatever this machine has
    // installed) that is the Baseline provider.
    // The Fortran return convention is part of the identity, and provenance
    // reports it.
    auto f2c = fixture(SWAP_PROVIDER_B, false);
    f2c.fortran_returns = blasius::fortran_returns::f2c;
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, f2c));
    CHECK(lp64_tag() == 2);
    p = blasius::explain(field::provider, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(contains(p->value, "swap_provider_b") && contains(p->value, ",fortran_returns=f2c"));

    CHECK_OK(blasius::set_auto_order(blasius::dense_lp64, {}));
    if (TEST_SHIPPED_BASELINE == 0) { // nothing to swap to: the old provider serves
        CHECK_ERR(blasius::set_provider(blasius::dense_lp64, word("auto")), status::no_provider);
        CHECK(lp64_tag() == 2);
        return 0;
    }
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, word("auto")));
    CHECK(lp64_tag() == 1); // the Baseline provider's plain dot product
    p = blasius::explain(field::provider, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(p->value == "auto");
    CHECK(p->source == blasius::source::application);

    // A Swap to auto with a name-decoration key is refused before any search,
    // and the Slot keeps what it had.
    CHECK_ERR(blasius::set_provider(blasius::dense_lp64, {.name = "auto", .suffix = "64_"}), status::bad_value);
    CHECK(lp64_tag() == 1);
    p = blasius::explain(field::provider, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(p->value == "auto");
    return 0;
}

// ---- invalid input ----------------------------------------------------------

void expect_invalid_provider(const blasius::provider_spec& spec, blasius::slot s, status want) {
    CHECK_ERR(blasius::set_provider(s, spec), want);
    CHECK_ERR(blasius::default_provider(s, spec), want);
    CHECK_ERR(blasius::set_baseline(s, spec), want);
    CHECK_ERR(blasius::default_baseline(s, spec), want);
}

void invalid_inputs() {
    expect_invalid_provider({}, blasius::dense_lp64, status::incomplete_identity);
    expect_invalid_provider({.prefix = "fx_"}, blasius::dense_all, status::incomplete_identity);

    // A path or lib= cannot serve both widths.
    const auto path = fixture(SWAP_PROVIDER_A, false);
    expect_invalid_provider(path, blasius::dense_all, status::bad_value);
    expect_invalid_provider(path, blasius::sparse_all, status::bad_value);
    expect_invalid_provider({.lib = "libopenblas.so.0"}, blasius::dense_all, status::bad_value);

    expect_invalid_provider({.name = "mkl", .path = "/opt/lib/libmkl_rt.so"}, blasius::dense_lp64, status::bad_value);
    expect_invalid_provider({.name = "mkl", .binding = static_cast<blasius::binding>(99)}, blasius::dense_lp64, status::bad_value);
    expect_invalid_provider(word("mkl,threading=serial"), blasius::dense_lp64, status::bad_value);
    // A view the C layer could not see whole (the wrapper's own refusal).
    expect_invalid_provider(word(std::string_view("mkl\0x", 5)), blasius::dense_lp64, status::bad_value);
    expect_invalid_provider(word("mkl"), static_cast<blasius::slot>(6), status::bad_value);
    expect_invalid_provider(word("mkl"), static_cast<blasius::slot>(-1), status::bad_value);
    CHECK_ERR(blasius::set_baseline(blasius::dense_lp64, word("auto")), status::bad_value);
    // path= on auto, and each name-decoration key on auto: the same refusal.
    const std::array<blasius::provider_spec, 5> on_auto{
        {
         {.name = "auto", .path = "/opt/lib/libfoo.so"},
         {.name = "auto", .prefix = "64_"},
         {.name = "auto", .suffix = "64_"},
         {.name = "auto", .fortran_prefix = "64_"},
         {.name = "auto", .fortran_suffix = "64_"},
         }
    };
    for (const auto& spec : on_auto) {
        for (const auto s : {blasius::dense_lp64, blasius::dense_all, blasius::sparse_ilp64}) {
            expect_invalid_provider(spec, s, status::bad_value);
        }
    }

    const std::array<std::string_view, 2> with_auto{"mkl", "auto"};
    const std::array<std::string_view, 1> with_keys{"mkl,threading=serial"};
    // A NUL inside a word: the wrapper's refusal, where C would see a cut word.
    const std::array<std::string_view, 2> with_nul{"mkl", std::string_view("ao\0cl", 5)};
    const std::array<std::string_view, 1> with_path{"/opt/lib/libmkl_rt.so"};
    CHECK_ERR(blasius::set_auto_order(blasius::dense_lp64, with_auto), status::bad_value);
    CHECK_ERR(blasius::default_auto_order(blasius::dense_lp64, with_keys), status::bad_value);
    CHECK_ERR(blasius::set_auto_order(blasius::dense_lp64, with_nul), status::bad_value);
    CHECK_ERR(blasius::set_auto_order(blasius::dense_lp64, with_path), status::bad_value);
    CHECK_ERR(blasius::set_auto_order(static_cast<blasius::slot>(9), {}), status::bad_value);

    CHECK_ERR(blasius::set_threads(-1), status::bad_value);
    CHECK_ERR(blasius::default_threads(-8), status::bad_value);
    CHECK_ERR(blasius::set_on_missing(static_cast<blasius::on_missing>(7)), status::bad_value);
    CHECK_ERR(blasius::default_on_missing(static_cast<blasius::on_missing>(-1)), status::bad_value);
    CHECK_ERR(blasius::set_sparse_on_missing(static_cast<blasius::sparse_on_missing>(3)), status::bad_value);
    CHECK_ERR(blasius::set_fortran_unserved(static_cast<blasius::fortran_unserved>(2)), status::bad_value);
    CHECK_ERR(blasius::set_nancheck(static_cast<blasius::nancheck>(7)), status::bad_value);
    CHECK_ERR(blasius::default_nancheck(static_cast<blasius::nancheck>(7)), status::bad_value);
    CHECK_ERR(blasius::set_row_major(static_cast<blasius::row_major>(7)), status::bad_value);
    CHECK_ERR(blasius::default_row_major(static_cast<blasius::row_major>(7)), status::bad_value);
    CHECK_ERR(blasius::set_load(static_cast<blasius::load>(7)), status::bad_value);
    CHECK_ERR(blasius::default_load(static_cast<blasius::load>(7)), status::bad_value);
    CHECK_ERR(blasius::set_log(""), status::bad_value);
    CHECK_ERR(blasius::default_log(""), status::bad_value);
    CHECK_ERR(blasius::set_log("warn\ning"), status::bad_value);
    CHECK_ERR(blasius::set_log(std::string_view("info\0", 5)), status::bad_value);
    {
        const std::array<std::string_view, 1> comma{"/a.so,/b.so"};
        const std::array<std::string_view, 1> empty{""};
        CHECK_ERR(blasius::set_adapter_pin_libs(comma), status::bad_value);
        CHECK_ERR(blasius::default_adapter_pin_libs(empty), status::bad_value);
    }
    CHECK_ERR(blasius::set_preload(static_cast<blasius::preload>(4)), status::bad_value);
    CHECK_ERR(blasius::default_preload(static_cast<blasius::preload>(0xffffffffu)), status::bad_value);

    CHECK_ERR(blasius::explain(static_cast<field>(42), blasius::dense_lp64), status::bad_value);
    CHECK_ERR(blasius::explain(field::provider, blasius::dense_all), status::bad_value);
    CHECK_ERR(blasius::explain(field::baseline, static_cast<blasius::slot>(17)), status::bad_value);

    // Nothing above was recorded.
    expect_field(field::threads, blasius::dense_lp64, "(unset)", source::default_search);
}

int case_invalid() {
    CHECK_ERR(blasius::set_config_file(std::string_view("/etc/a\0b", 8)), status::bad_value);
    CHECK_ERR(blasius::set_config_text(std::string_view("threads = 2\0", 12)), status::bad_value);
    invalid_inputs();
    // The same after resolution, where set_provider would Swap: still refused
    // before anything is opened.
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, fixture(SWAP_PROVIDER_A, false)));
    CHECK_OK(blasius::set_provider(blasius::dense_ilp64, fixture(SWAP_PROVIDER_A, true)));
    CHECK(lp64_tag() == 1 && ilp64_tag() == 1);
    invalid_inputs();
    CHECK(lp64_tag() == 1 && ilp64_tag() == 1);
    return 0;
}

// ---- config injection ------------------------------------------------------

int case_config_text() {
    setenv("BLASIUS_THREADS", "4", 1);
    CHECK_OK(blasius::set_config_text("# injected\nthreads = 2\nnancheck = \"off\"\n"));
    CHECK_OK(blasius::default_nancheck(blasius::nancheck::on));
    CHECK_OK(blasius::default_row_major(blasius::row_major::fast));

    // File rank: above the Consumer default ...
    auto p = blasius::explain(field::nancheck, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(eq(p->value, "off") && p->source == source::file);
    CHECK(p->origin.has_value() && p->origin->starts_with("<injected>"));
    CHECK(find_shadowed(*p, source::consumer_default, "on", shadow_reason::lower_tier) != nullptr);
    expect_field(field::row_major, blasius::dense_lp64, "fast", source::consumer_default);

    // ... and below the environment.
    p = blasius::explain(field::threads, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(eq(p->value, "4") && p->source == source::env && eq(p->origin, "BLASIUS_THREADS"));
    const blasius::shadowed* s = find_shadowed(*p, source::file, "2", shadow_reason::lower_tier);
    CHECK(s != nullptr && s->origin.has_value() && s->origin->starts_with("<injected>"));

    // An Application override still beats the environment.
    CHECK_OK(blasius::set_threads(6));
    expect_field(field::threads, blasius::dense_lp64, "6", source::application);

    // After first use (the explain above read the sources) injection is refused.
    CHECK_ERR(blasius::set_config_text("threads = 9\n"), status::already_resolved);
    CHECK_ERR(blasius::set_config_file("/nonexistent/blasius.toml"), status::already_resolved);
    expect_field(field::threads, blasius::dense_lp64, "6", source::application);
    return 0;
}

// Injection is refused once a BLAS call made first use, even with no explain.
int case_config_after_call() {
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, fixture(SWAP_PROVIDER_A, false)));
    CHECK(lp64_tag() == 1);
    CHECK_ERR(blasius::set_config_text("threads = 9\n"), status::already_resolved);
    CHECK_ERR(blasius::set_config_file("/nonexistent/blasius.toml"), status::already_resolved);
    expect_field(field::threads, blasius::dense_lp64, "(unset)", source::default_search);
    return 0;
}

// ---- buffer protocol: the wrapper owns the retry ---------------------------------

int case_buffer() {
    // A value longer than the wrapper's first buffer, so explain retries.
    const std::string long_level(3000, 'x');
    CHECK_OK(blasius::default_log("info"));
    CHECK_SUCCESS(blasius::default_log("debug"), status::shadowed);
    CHECK_OK(blasius::set_log(long_level));

    const auto p = blasius::explain(field::log, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(eq(p->value, long_level) && p->source == source::application && is_me(p->caller));
    CHECK(p->shadowed.size() == 2);
    CHECK(eq(p->shadowed[0].value, "info") && p->shadowed[0].reason == shadow_reason::lower_tier);
    CHECK(eq(p->shadowed[1].value, "debug") && p->shadowed[1].reason == shadow_reason::conflict);
    CHECK(is_me(p->shadowed[0].caller) && is_me(p->shadowed[1].caller));

    // The result owns its strings: it outlives every later call.
    const auto copy = *p;
    CHECK_OK(blasius::set_log("error"));
    CHECK(eq(copy.value, long_level));
    expect_field(field::log, blasius::dense_lp64, "error", source::application);
    return 0;
}

// ---- Python attribution ---------------------------------------------------------

int case_attribution() {
    blasius_private_attribute_next("mypkg.linalg", "/site/mypkg/linalg.py");
    CHECK_OK(blasius::default_threads(2));
    auto p = blasius::explain(field::threads, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(eq(p->caller.object, "mypkg.linalg") && eq(p->caller.file, "/site/mypkg/linalg.py"));

    // Consumed: the next request is this executable's again.
    CHECK_OK(blasius::default_nancheck(blasius::nancheck::off));
    expect_field(field::nancheck, blasius::dense_lp64, "off", source::consumer_default);

    // Per thread: another thread's request does not pick it up.
    blasius_private_attribute_next("othermod", nullptr);
    bool other_ok = false;
    std::thread t([&other_ok] { other_ok = blasius::default_row_major(blasius::row_major::fast).has_value(); });
    t.join();
    CHECK(other_ok);
    expect_field(field::row_major, blasius::dense_lp64, "fast", source::consumer_default);
    // ... while the next request here does.
    const std::array<std::string_view, 1> order{"mkl"};
    CHECK_OK(blasius::set_auto_order(blasius::sparse_lp64, order));
    p = blasius::explain(field::auto_order, blasius::sparse_lp64);
    CHECK_OK(p);
    CHECK(eq(p->caller.object, "othermod") && !p->caller.file.has_value());

    // Cleared by (NULL, NULL); a later call replaces an earlier one.
    blasius_private_attribute_next("gone", "gone.py");
    blasius_private_attribute_next(nullptr, nullptr);
    CHECK_OK(blasius::set_load(blasius::load::lazy));
    expect_field(field::load, blasius::dense_lp64, "lazy", source::application);
    blasius_private_attribute_next("first", nullptr);
    blasius_private_attribute_next("second", "second.py");
    CHECK_OK(blasius::set_log("info"));
    p = blasius::explain(field::log, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(eq(p->caller.object, "second") && eq(p->caller.file, "second.py"));
    return 0;
}

// ---- status names, provider spec text --------------------------------------------

int case_status_names() {
    CHECK(blasius::status_string(status::ok) == "ok");
    CHECK(blasius::status_string(status::already_resolved) == "already_resolved");
    CHECK(blasius::status_string(status::refused_openmp_family) == "refused_openmp_family");
    CHECK(blasius::status_string(static_cast<status>(999)) == "unknown");
    // Every value has its own name, the C one.
    for (int i = BLASIUS_STATUS_OK; i <= BLASIUS_STATUS_UNSERVED; ++i) {
        const auto s = static_cast<status>(i);
        CHECK(blasius::status_string(s) == blasius_status_string(static_cast<blasius_status>(i)));
        CHECK(blasius::status_string(s) != "unknown");
        for (int j = BLASIUS_STATUS_OK; j < i; ++j) {
            CHECK(blasius::status_string(s) != blasius::status_string(static_cast<status>(j)));
        }
    }
    return 0;
}

// Which statuses a status-only call reports as its value and which as its
// error: every status the library names is listed here, so a
// new C enumerator fails this case until it is classified.
int case_status_split() {
    struct expected_side {
        const char* name;
        bool success;
    };
    constexpr expected_side kSides[] = {
        {"ok",                             true },
        {"incomplete_identity",            false},
        {"unknown_key",                    false},
        {"bad_value",                      false},
        {"buffer_too_small",               false},
        {"shadowed",                       true },
        {"already_resolved",               false},
        {"swapped_with_bypass",            true },
        {"library_not_found",              false},
        {"symbol_not_found",               false},
        {"no_provider",                    false},
        {"unsupported",                    false},
        {"provider_failure",               false},
        {"isolation_failed",               false},
        {"refused_same_names_both_widths", false},
        {"refused_openmp_family",          false},
        {"internal_error",                 false},
        {"unserved",                       false},
    };
    std::size_t known = 0;
    for (int i = 0; i < 32; ++i) { // every value blasius_status can hold (0..17 named)
        const std::string_view n = blasius_status_string(static_cast<blasius_status>(i));
        if (n == "unknown") {
            CHECK(!blasius::wrapper_detail::is_success(static_cast<status>(i))); // a value the header does not know is a failure
            continue;
        }
        ++known;
        const expected_side* side = nullptr;
        for (const auto& s : kSides) {
            if (n == s.name) { side = &s; }
        }
        if (side == nullptr) {
            std::fprintf(stderr, "status %d (%.*s) is not classified in this test\n", i, static_cast<int>(n.size()), n.data());
            return 1;
        }
        const auto s = static_cast<status>(i);
        CHECK(blasius::wrapper_detail::is_success(s) == side->success);
        // The same split through a call's result.
        const auto r = blasius::wrapper_detail::result(static_cast<blasius_status>(i));
        CHECK(r.has_value() == side->success);
        CHECK((r.has_value() ? *r : r.error()) == s);
        std::printf("  %-32.*s -> %s\n", static_cast<int>(n.size()), n.data(), side->success ? "value" : "error");
    }
    CHECK(known == std::size(kSides));

    // Through the public calls: a shadowed Consumer default is a value, a bad one an error.
    CHECK_OK(blasius::default_threads(2));
    CHECK_SUCCESS(blasius::default_threads(3), status::shadowed);
    const auto bad = blasius::default_threads(-1);
    CHECK(!bad && bad.error() == status::bad_value);
    return 0;
}

int case_spec_text() {
    // parse: strings land in the caller's storage.
    char storage[64];
    const auto s = blasius::provider_spec::parse("/opt/lib/libopenblas64_.so,suffix=64_,threading=serial", storage);
    CHECK_OK(s);
    CHECK(s->path == "/opt/lib/libopenblas64_.so" && s->suffix == "64_" && s->threading == blasius::threading::serial);
    CHECK(!s->name && !s->prefix && !s->binding && !s->omp && s->path && s->suffix);
    CHECK(s->path->data() >= storage && s->path->data() < storage + sizeof storage);
    // (Each parse below gets its own storage: `s` still points into `storage`.)
    char other[64];
    const auto e = blasius::provider_spec::parse("mkl,prefix=", other);
    CHECK_OK(e);
    CHECK(e->name == "mkl" && e->prefix.has_value() && e->prefix->empty() && !e->suffix); // stated empty vs not stated
    char tiny[2];
    CHECK_ERR(blasius::provider_spec::parse("mkl,threading=serial", tiny), status::buffer_too_small);
    char scratch[64];
    CHECK_ERR(blasius::provider_spec::parse("mkl,colour=blue", scratch), status::unknown_key);
    CHECK_ERR(blasius::provider_spec::parse(std::string_view("mkl\0", 4), scratch), status::bad_value);

    // to_string: owned text, the same as the C format, escaping commas.
    const auto text = s->to_string();
    CHECK_OK(text);
    CHECK(*text == "/opt/lib/libopenblas64_.so,suffix=64_,threading=serial");
    const blasius::provider_spec comma{.path = "/opt/a,b/libx.so", .prefix = ""};
    const auto escaped = comma.to_string();
    CHECK_OK(escaped);
    char back_storage[64];
    const auto back = blasius::provider_spec::parse(*escaped, back_storage);
    CHECK_OK(back);
    CHECK(back->path == "/opt/a,b/libx.so" && back->prefix == "" && !back->suffix);
    const std::string long_path = "/opt/" + std::string(200, 'p') + "/libx.so"; // past the first buffer
    const auto long_text = blasius::provider_spec{.path = long_path}.to_string();
    CHECK_OK(long_text);
    CHECK(*long_text == long_path);
    CHECK_ERR(blasius::provider_spec{}.to_string(), status::incomplete_identity);

    // Enum fields: not stated is std::nullopt (C UNSET), both ways.
    char enums[64];
    const auto en = blasius::provider_spec::parse("mkl,binding=runtime_load,omp=gnu", enums);
    CHECK_OK(en);
    CHECK(en->binding == blasius::binding::runtime_load && en->omp == blasius::omp::gnu && !en->lapacke && !en->threading && !en->backend);
    const auto en_text =
        blasius::provider_spec{.name = "mkl", .lapacke = blasius::lapacke::auto_, .backend = blasius::backend::cpu}.to_string();
    CHECK_OK(en_text);
    CHECK(*en_text == "mkl,lapacke=auto,backend=cpu");
    CHECK_ERR((blasius::provider_spec{.name = "mkl", .lib = "libmkl_rt.so"}.to_string()), status::bad_value);

    // The Fortran return convention round-trips; a bad value is refused.
    char fr[64];
    const auto f2c = blasius::provider_spec::parse("/opt/lib/libg77lapack.so,fortran_returns=f2c", fr);
    CHECK_OK(f2c);
    CHECK(f2c->fortran_returns == blasius::fortran_returns::f2c && !en->fortran_returns);
    const auto f2c_text = f2c->to_string();
    CHECK_OK(f2c_text);
    CHECK(*f2c_text == "/opt/lib/libg77lapack.so,fortran_returns=f2c");
    const auto intel_text = blasius::provider_spec{.name = "mkl", .fortran_returns = blasius::fortran_returns::intel}.to_string();
    CHECK_OK(intel_text);
    CHECK(*intel_text == "mkl,fortran_returns=intel");

    // The CBLAS source round-trips, as the LAPACKE source does.
    char cb[64];
    const auto cblas_spec = blasius::provider_spec::parse("auto,lapacke=native,cblas=adapter", cb);
    CHECK_OK(cblas_spec);
    CHECK(cblas_spec->cblas == blasius::cblas::adapter && cblas_spec->lapacke == blasius::lapacke::native && !en->cblas);
    const auto cblas_text = cblas_spec->to_string();
    CHECK_OK(cblas_text);
    CHECK(*cblas_text == "auto,lapacke=native,cblas=adapter");
    CHECK_ERR(blasius::provider_spec::parse("mkl,cblas=auto_", cb), status::bad_value);
    CHECK_ERR(blasius::provider_spec::parse("mkl,fortran_returns=g77", fr), status::bad_value);
    CHECK_ERR((blasius::provider_spec{.name = "mkl", .fortran_returns = static_cast<blasius::fortran_returns>(9)}.to_string()),
              status::bad_value);
    return 0;
}

// The log sink through the wrapper: callables, the record
// view, the tiers, and the replaced callable destroyed once the set returns.
int case_log_sink() {
    struct seen {
        blasius::log_record rec; // views into the call: only the scalars are read after it
        std::string message, provider;
        int n = 0;
    };
    seen app;
    seen consumer;
    auto token = std::make_shared<int>(0); // held by the Consumer-default callable while it lives
    int next = 2;
    const auto warn = [&] { (void)blasius::default_threads(next++); }; // a conflicting Consumer default: a Warning
    CHECK_SUCCESS(blasius::default_threads(1), status::ok);

    CHECK_SUCCESS(blasius::default_log_sink([&consumer, token](const blasius::log_record& r) {
                      consumer.rec = r;
                      consumer.message = std::string{r.message};
                      ++consumer.n;
                  }),
                  status::ok);
    CHECK(token.use_count() == 2);
    warn();
    CHECK(consumer.n == 1);
    CHECK(consumer.rec.event == blasius::log_event::consumer_default_conflict);
    CHECK(consumer.rec.level == blasius::log_level::warning);
    CHECK(!consumer.rec.slot.has_value());
    CHECK(consumer.message.starts_with("conflicting Consumer defaults for threads"));

    // An Application override wins, and explain says who set it.
    bool refused_inside = false;
    CHECK_SUCCESS(blasius::set_log_sink([&](const blasius::log_record& r) {
                      app.rec = r;
                      ++app.n;
                      // A wrapper set from inside a sink is refused, not deadlocked.
                      refused_inside = !blasius::set_log_sink(nullptr) && blasius::set_log_sink(nullptr).error() == status::unsupported;
                  }),
                  status::ok);
    warn();
    CHECK(app.n == 1 && consumer.n == 1 && refused_inside);
    const auto p = blasius::explain(field::log_sink, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(eq(p->value, "callback") && p->source == source::application && is_me(p->caller));
    CHECK(p->shadowed.size() == 1 && p->shadowed[0].source == source::consumer_default);

    // Cleared: back to the Consumer default; replaced: its callable is gone.
    CHECK_SUCCESS(blasius::set_log_sink(nullptr), status::ok);
    warn();
    CHECK(app.n == 1 && consumer.n == 2);
    CHECK_SUCCESS(blasius::default_log_sink(nullptr), status::ok);
    CHECK(token.use_count() == 1);
    const auto q = blasius::explain(field::log_sink, blasius::dense_lp64);
    CHECK_OK(q);
    CHECK(eq(q->value, "stderr") && q->source == source::default_search);

    // A sink that throws: the record is dropped, the caller carries on.
    CHECK_SUCCESS(blasius::set_log_sink([](const blasius::log_record&) {
#if defined(__cpp_exceptions)
                      throw 1;
#endif
                  }),
                  status::ok);
    warn();
    CHECK_SUCCESS(blasius::set_log_sink(nullptr), status::ok);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    wrapper_test::clean_environment();
    g_exe = std::string(wrapper_test::base(argv[0]));
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <case>\n", argv[0]);
        return 2;
    }
    const std::string_view c = argv[1];
    if (c == "fields") { return case_fields(); }
    if (c == "consumer") { return case_consumer(); }
    if (c == "swap") { return case_swap(); }
    if (c == "invalid") { return case_invalid(); }
    if (c == "config_text") { return case_config_text(); }
    if (c == "config_after_call") { return case_config_after_call(); }
    if (c == "buffer") { return case_buffer(); }
    if (c == "attribution") { return case_attribution(); }
    if (c == "status_names") { return case_status_names(); }
    if (c == "status_split") { return case_status_split(); }
    if (c == "spec_text") { return case_spec_text(); }
    if (c == "log_sink") { return case_log_sink(); }
    std::fprintf(stderr, "unknown case '%s'\n", argv[1]);
    return 2;
}
