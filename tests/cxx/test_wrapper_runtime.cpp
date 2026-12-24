// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_wrapper_runtime.cpp
 * @brief The run-time half of the C++ wrapper against the real libblasius: the cases of
 *        tests/capi/test_runtime_c.c through blasius.hpp, with the same fixtures
 *        and the same expected results: introspection, the three lookups (untyped and typed),
 *        coverage, the eager load and the thread endpoint.
 *
 * Built with -fno-exceptions. Each case runs in its own process
 * (`test_wrapper_runtime <case>`): a Slot resolves once per process.
 *
 * Fixtures:
 *   SWAP_PROVIDER_A, _B  prefix fx_, ILP64 suffix 64_; cblas_ddot returns the
 *                        tag (1 or 2) times the dot product; a plain-named
 *                        openblas_get_num_threads returns 1000 + tag.
 *   COVERAGE_PROVIDER    prefix fxc_, LP64: every dense routine but
 *                        cblas_drotmg and LAPACKE_dgesv; no thread control.
 *   GAP_BASELINE_LIB     prefix fxb_: serves cblas_drotmg and LAPACKE_dgesv.
 */
#include <cstdint>
#include <dlfcn.h>

#include "wrapper_test.hpp"

#if !defined(SWAP_PROVIDER_A) || !defined(COVERAGE_PROVIDER) || !defined(GAP_BASELINE_LIB)
#error "SWAP_PROVIDER_A/_B, COVERAGE_PROVIDER and GAP_BASELINE_LIB must name the fixture libraries"
#endif

namespace {

using blasius::field;
using blasius::source;
using blasius::status;
using blasius::width;
using wrapper_test::base;
using wrapper_test::eq;
using wrapper_test::show;

using ddot_t = double(int, const double*, int, const double*, int);
// A looked-up entry is the provider's own function, so a typed lookup names the type the provider
// defines it with: the fixture's fx_cblas_ddot64_ takes `long long`. The same layout spelled
// `blasius_int64` (`long` here) is a different function type, which Clang's function-type check
// (UBSan `function`) reports on the call.
using ddot64_t = double(long long, const double*, long long, const double*, long long);
using int_t = int();

// What blasius_get_build_info should report: the CMake configuration
// (BLASIUS_BUILD_INFO_EXPECTED), read once here.
constexpr bool kBuiltAdapter = BUILD_INFO_LAPACKE_ADAPTER != 0;
constexpr int kBuiltPinSlots = BUILD_INFO_ADAPTER_PIN_SLOTS;

constexpr double kOnes[3] = {1.0, 1.0, 1.0};

int tag_of(double r) { return r == 3.0 ? 1 : (r == 6.0 ? 2 : 0); }

// Which fixture serves dense LP64: 1 (A), 2 (B), 0 (neither).
int lp64_tag() { return tag_of(cblas_ddot(3, kOnes, 1, kOnes, 1)); }
int ilp64_tag() { return tag_of(cblas_ddot_64(3, kOnes, 1, kOnes, 1)); }

// The tag of a looked-up cblas_ddot.
int fn_tag(const blasius::symbol& fn) { return tag_of(fn.as<ddot_t>()(3, kOnes, 1, kOnes, 1)); }

blasius::provider_spec fixture(std::string_view path, std::string_view prefix, bool ilp64) {
    return {.path = path, .prefix = prefix, .suffix = ilp64 ? "64_" : ""};
}

blasius::provider_spec swap_fixture(int tag, bool ilp64) { return fixture(tag == 1 ? SWAP_PROVIDER_A : SWAP_PROVIDER_B, "fx_", ilp64); }

void print_slot(const char* what, const blasius::slot_info& i) {
    std::printf("%s: active=%d name=%s path=%s prefix='%s' suffix='%s' binding=%d thread_control=%d backend=%d swaps=%llu "
                "last_failure=%s (%s) isolation{primed=%d rebound=%d initialised=%d prepare_ns>0=%d}\n",
                what, i.active ? 1 : 0, show(i.provider_name), i.library_path ? std::string(base(*i.library_path)).c_str() : "(null)",
                show(i.prefix), show(i.suffix), i.binding ? static_cast<int>(*i.binding) : 0, static_cast<int>(i.thread_control),
                i.backend ? static_cast<int>(*i.backend) : 0, static_cast<unsigned long long>(i.swap_count),
                wrapper_test::name(i.last_failure_status).c_str(), show(i.last_failure), i.isolation.primed ? 1 : 0,
                i.isolation.rebound ? 1 : 0, i.isolation.initialised ? 1 : 0, i.isolation.prepare_ns > 0 ? 1 : 0);
}

// Two reports of a Slot say the same thing.
bool same_slot(const blasius::slot_info& a, const blasius::slot_info& b) {
    return a.active == b.active && a.provider_name == b.provider_name && a.library_path == b.library_path && a.prefix == b.prefix &&
        a.suffix == b.suffix && a.binding == b.binding && a.thread_control == b.thread_control && a.backend == b.backend &&
        a.swap_count == b.swap_count && a.last_failure_status == b.last_failure_status && a.last_failure == b.last_failure &&
        a.isolation.primed == b.isolation.primed && a.isolation.rebound == b.isolation.rebound &&
        a.isolation.initialised == b.isolation.initialised && a.isolation.prepare_ns == b.isolation.prepare_ns;
}

blasius::slot_info info(blasius::slot s) {
    auto r = blasius::get_slot_info(s);
    CHECK_OK(r);
    return *std::move(r);
}

// ---- introspection --------------------------------------------------------------

int case_introspect() {
    // Nothing resolved yet, and asking resolves nothing.
    for (const blasius::slot s : {blasius::dense_lp64, blasius::dense_ilp64, blasius::sparse_lp64, blasius::sparse_ilp64}) {
        const auto i = info(s);
        CHECK(!i.active && i.swap_count == 0 && !i.provider_name && !i.library_path);
        CHECK(!i.prefix && !i.binding && !i.backend);
        CHECK(i.last_failure_status == status::ok && !i.last_failure);
    }

    // The fake Active provider: name, path, mangling, Binding mode, Swap counter.
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, swap_fixture(1, false)));
    CHECK(lp64_tag() == 1);
    auto i = info(blasius::dense_lp64);
    print_slot("dense lp64 after first call", i);
    CHECK(i.active);
    CHECK(eq(i.provider_name, base(SWAP_PROVIDER_A)));
    CHECK(eq(i.library_path, SWAP_PROVIDER_A));
    CHECK(eq(i.prefix, "fx_") && eq(i.suffix, ""));
    CHECK(i.binding == blasius::binding::runtime_load);
    CHECK(i.thread_control == blasius::thread_control::openblas);
    CHECK(i.backend == blasius::backend::cpu);
    CHECK(i.swap_count == 1);
    CHECK(i.last_failure_status == status::ok && !i.last_failure);
    CHECK(i.isolation.prepare_ns > 0);

    // A Swap to B moves the counter.
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, swap_fixture(2, false)));
    i = info(blasius::dense_lp64);
    CHECK(eq(i.library_path, SWAP_PROVIDER_B) && i.swap_count == 2);

    // A failed Swap: the last failure's status and reason; B keeps serving.
    CHECK_ERR(blasius::set_provider(blasius::dense_lp64, fixture("/nonexistent/libblasius_no_such_provider.so", "fx_", false)),
              status::library_not_found);
    const auto failed = info(blasius::dense_lp64);
    print_slot("dense lp64 after a failed Swap", failed);
    CHECK(eq(failed.library_path, SWAP_PROVIDER_B) && failed.swap_count == 2);
    CHECK(failed.last_failure_status == status::library_not_found);
    CHECK(wrapper_test::contains(failed.last_failure, "open"));
    CHECK(lp64_tag() == 2);

    // An ILP64 Swap leaves the LP64 report unchanged.
    CHECK_OK(blasius::set_provider(blasius::dense_ilp64, swap_fixture(1, true)));
    CHECK(ilp64_tag() == 1);
    CHECK_OK(blasius::set_provider(blasius::dense_ilp64, swap_fixture(2, true)));
    CHECK(ilp64_tag() == 2);
    CHECK(same_slot(info(blasius::dense_lp64), failed));
    i = info(blasius::dense_ilp64);
    print_slot("dense ilp64 after two Swaps", i);
    CHECK(eq(i.library_path, SWAP_PROVIDER_B) && eq(i.suffix, "64_") && i.swap_count == 2);
    CHECK(i.last_failure_status == status::ok);

    // Sparse, after the Slot's first use.
    CHECK(blasius::sparse_provider_name(width::lp64) == "reference");
    i = info(blasius::sparse_lp64);
    print_slot("sparse lp64", i);
    CHECK(i.active && eq(i.provider_name, "reference") && !i.library_path);
    CHECK(!i.prefix && !i.suffix && !i.binding);
    CHECK(i.backend == blasius::backend::cpu && i.swap_count == 1);

    // Invalid input.
    CHECK_ERR(blasius::get_slot_info(blasius::dense_all), status::bad_value);
    CHECK_ERR(blasius::get_slot_info(blasius::sparse_all), status::bad_value);
    CHECK_ERR(blasius::get_slot_info(static_cast<blasius::slot>(6)), status::bad_value);
    CHECK_ERR(blasius::get_slot_info(static_cast<blasius::slot>(-1)), status::bad_value);
    return 0;
}

// ---- spec lookup -------------------------------------------------------------------

int case_lookup() {
    // A fresh process, no call made: the Default search starts from the
    // Baseline provider, here fixture A.
    CHECK_OK(blasius::set_baseline(blasius::dense_lp64, swap_fixture(1, false)));
    CHECK(!info(blasius::dense_lp64).active);

    auto fn = blasius::lookup("cblas_ddot", width::lp64);
    CHECK_OK(fn);
    CHECK(fn->get() != nullptr && fn_tag(*fn) == 1);
    const auto i = info(blasius::dense_lp64);
    CHECK(i.active && eq(i.library_path, SWAP_PROVIDER_A) && i.swap_count == 1);
    const auto p = blasius::explain(field::provider, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(p->source == source::default_search);

    // Typed: the same entry, as its own type.
    const auto typed = blasius::lookup<ddot_t>("cblas_ddot", width::lp64);
    CHECK_OK(typed);
    CHECK(*typed == fn->as<ddot_t>() && tag_of((*typed)(3, kOnes, 1, kOnes, 1)) == 1);

    // The pointer keeps calling A after a Swap to B; dispatch follows B.
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, swap_fixture(2, false)));
    CHECK(lp64_tag() == 2);
    CHECK(fn_tag(*fn) == 1);
    const auto after = blasius::lookup("cblas_ddot", width::lp64);
    CHECK_OK(after);
    CHECK(fn_tag(*after) == 2 && fn_tag(*fn) == 1);
    std::printf("lookup: pointer from before the Swap tags %d, after %d, dispatch %d\n", fn_tag(*fn), fn_tag(*after), lp64_tag());

    // A routine neither B nor its Baseline provider (A) serves is Unserved.
    CHECK_ERR(blasius::lookup("cblas_dnrm2", width::lp64), status::unserved);
    CHECK_ERR(blasius::lookup<ddot_t>("cblas_dnrm2", width::lp64), status::unserved);
    // The C++ mirrors of the info helpers (blasius_lapack_info.h).
    CHECK(blasius::lapack_info_status(BLASIUS_LAPACK_INFO_UNSERVED) == status::unserved);
    CHECK(blasius::lapack_info_is_blasius(std::int64_t{BLASIUS_LAPACK_INFO_UNSERVED}));
    CHECK(blasius::lapack_info_status(-1010) == status::ok && !blasius::lapack_info_is_blasius(0));

    // ILP64 resolves on its own.
    CHECK_OK(blasius::set_provider(blasius::dense_ilp64, swap_fixture(1, true)));
    const auto d64 = blasius::lookup<ddot64_t>("cblas_ddot", width::ilp64);
    CHECK_OK(d64);
    CHECK((*d64)(3, kOnes, 1, kOnes, 1) == 3.0);

    // BLASius's own NaN-check pair needs no provider.
    const auto nan = blasius::lookup<int_t>("LAPACKE_get_nancheck", width::lp64);
    CHECK_OK(nan);
    CHECK((*nan)() == 0 || (*nan)() == 1);

    // Invalid input: only canonical routine names, one width.
    CHECK_ERR(blasius::lookup("cblas_ddot_64", width::lp64), status::bad_value);
    CHECK_ERR(blasius::lookup("openblas_get_num_threads", width::lp64), status::bad_value);
    CHECK_ERR(blasius::lookup("", width::lp64), status::bad_value);
    CHECK_ERR(blasius::lookup(std::string_view("cblas_ddot\0", 11), width::lp64), status::bad_value);
    CHECK_ERR(blasius::lookup("cblas_ddot", static_cast<width>(2)), status::bad_value);
    return 0;
}

// ---- named lookup -----------------------------------------------------------------------

int case_named() {
    const auto a = swap_fixture(1, false);
    const auto b = swap_fixture(2, false);
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, a));
    CHECK(lp64_tag() == 1);
    const auto before = info(blasius::dense_lp64);

    // B's entry while A stays Active, and the Swap counter does not move.
    const auto fn = blasius::lookup_named(b, width::lp64, "cblas_ddot");
    CHECK_OK(fn);
    CHECK(fn->get() != nullptr && fn_tag(*fn) == 2);
    CHECK(lp64_tag() == 1);
    auto i = info(blasius::dense_lp64);
    CHECK(same_slot(i, before) && i.swap_count == 1);
    std::printf("named: B's ddot tags %d; Active still tags %d; swap_count %llu\n", fn_tag(*fn), lp64_tag(),
                static_cast<unsigned long long>(i.swap_count));
    const auto typed = blasius::lookup_named<ddot_t>(b, width::lp64, "cblas_ddot");
    CHECK_OK(typed);
    CHECK(tag_of((*typed)(3, kOnes, 1, kOnes, 1)) == 2);

    // An unopenable provider: an error, and nothing changes (not even the
    // Slot's last failure: it was no Swap).
    CHECK_ERR(blasius::lookup_named(fixture("/nonexistent/libblasius_no_such_provider.so", "fx_", false), width::lp64, "cblas_ddot"),
              status::library_not_found);
    CHECK(same_slot(info(blasius::dense_lp64), before));
    CHECK(lp64_tag() == 1);

    // A library that opens but does not respond under the stated mangling.
    CHECK_ERR(blasius::lookup_named(fixture(SWAP_PROVIDER_B, "nope_", false), width::lp64, "cblas_ddot"), status::symbol_not_found);

    // A Swap to the named provider afterwards reuses what it prepared.
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, b));
    CHECK(lp64_tag() == 2);
    CHECK(info(blasius::dense_lp64).swap_count == 2);

    // ILP64, by the width argument.
    const auto d64 = blasius::lookup_named<ddot64_t>(swap_fixture(2, true), width::ilp64, "cblas_ddot");
    CHECK_OK(d64);
    CHECK((*d64)(3, kOnes, 1, kOnes, 1) == 6.0);

    // Invalid input.
    CHECK_ERR(blasius::lookup_named({}, width::lp64, "cblas_ddot"), status::incomplete_identity);
    CHECK_ERR(blasius::lookup_named({.name = "auto"}, width::lp64, "cblas_ddot"), status::unsupported);
    CHECK_ERR(blasius::lookup_named(b, width::lp64, "no_such_routine"), status::bad_value);
    CHECK_ERR(blasius::lookup_named(b, static_cast<width>(5), "cblas_ddot"), status::bad_value);
    return 0;
}

// ---- raw lookup ----------------------------------------------------------------------------

int case_raw() {
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, swap_fixture(1, false)));

    // Resolves the Slot first, as spec lookup does.
    const auto fn = blasius::lookup_raw<int_t>("openblas_get_num_threads", width::lp64);
    CHECK_OK(fn);
    CHECK(*fn != nullptr && (*fn)() == 1001); // the plain name, verbatim: 1000 + A's tag
    std::printf("raw: openblas_get_num_threads() = %d\n", (*fn)());

    // Verbatim: the mangled name is a name like any other.
    const auto mangled = blasius::lookup_raw("fx_cblas_ddot", width::lp64);
    CHECK_OK(mangled);
    CHECK(fn_tag(*mangled) == 1);
    CHECK_ERR(blasius::lookup_raw("cblas_ddot", width::lp64), status::symbol_not_found);

    // A missing name is not-found.
    CHECK_ERR(blasius::lookup_raw("blasius_no_such_symbol_anywhere", width::lp64), status::symbol_not_found);

    CHECK_ERR(blasius::lookup_raw("", width::lp64), status::bad_value);
    CHECK_ERR(blasius::lookup_raw("openblas_get_num_threads", static_cast<width>(-1)), status::bad_value);
    return 0;
}

// ---- coverage -----------------------------------------------------------------------------------

int case_coverage() {
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, fixture(COVERAGE_PROVIDER, "fxc_", false)));
    CHECK_OK(blasius::set_baseline(blasius::dense_lp64, fixture(GAP_BASELINE_LIB, "fxb_", false)));

    // Neither query resolves an empty Slot.
    CHECK_ERR(blasius::get_coverage(blasius::dense_lp64), status::no_provider);
    CHECK_ERR(blasius::get_route("cblas_ddot", width::lp64), status::no_provider);

    CHECK_OK(blasius::lookup("cblas_dgemm", width::lp64)); // resolves, calls nothing

    // Exactly the two routines the fixture lacks, each gap->baseline.
    const auto c = blasius::get_coverage(blasius::dense_lp64);
    CHECK_OK(c);
    std::printf("coverage: active %s, baseline %s, %zu routines, %zu native, %zu adapter, %zu gaps:\n",
                std::string(base(c->active_provider.value_or(""))).c_str(),
                std::string(base(c->baseline_provider.value_or("(null)"))).c_str(), c->routine_count, c->native_count, c->adapter_count,
                c->gaps.size());
    for (const auto& g : c->gaps) {
        std::printf("  %s -> route %d, %s\n", show(g.routine), static_cast<int>(g.route),
                    std::string(base(g.provider.value_or("(null)"))).c_str());
    }
    CHECK(eq(c->active_provider, COVERAGE_PROVIDER));
    CHECK(eq(c->baseline_provider, GAP_BASELINE_LIB));
    CHECK(c->gaps.size() == 2);
    CHECK(eq(c->gaps[0].routine, "cblas_drotmg") && eq(c->gaps[1].routine, "LAPACKE_dgesv"));
    for (const auto& g : c->gaps) {
        CHECK(g.route == blasius::route::gap_baseline && eq(g.provider, GAP_BASELINE_LIB));
    }
    CHECK(c->adapter_count == 0 && c->native_count + 2 == c->routine_count);

    // The per-routine query agrees.
    for (const auto& g : c->gaps) {
        const auto r = blasius::get_route(*g.routine, width::lp64);
        CHECK_OK(r);
        std::printf("route: %s -> %d, %s\n", show(r->routine), static_cast<int>(r->route),
                    std::string(base(r->provider.value_or(""))).c_str());
        CHECK(r->routine == g.routine && r->route == blasius::route::gap_baseline && eq(r->provider, GAP_BASELINE_LIB));
    }
    auto r = blasius::get_route("cblas_ddot", width::lp64);
    CHECK_OK(r);
    CHECK(r->route == blasius::route::native && eq(r->provider, COVERAGE_PROVIDER));
    r = blasius::get_route("LAPACKE_dgetrf", width::lp64);
    CHECK_OK(r);
    CHECK(r->route == blasius::route::native);

    // Invalid input.
    CHECK_ERR(blasius::get_coverage(blasius::sparse_lp64), status::bad_value);
    CHECK_ERR(blasius::get_coverage(blasius::dense_all), status::bad_value);
    CHECK_ERR(blasius::get_coverage(blasius::dense_ilp64), status::no_provider);
    CHECK_ERR(blasius::get_route("LAPACKE_set_nancheck", width::lp64), status::bad_value);
    CHECK_ERR(blasius::get_route("no_such_routine", width::lp64), status::bad_value);
    CHECK_ERR(blasius::get_route("cblas_ddot", static_cast<width>(3)), status::bad_value);
    return 0;
}

#ifdef BYPASS_CONSUMER
// An override Consumer with BYPASS_OBJECT preloaded (the test sets
// LD_PRELOAD; on macOS the direct Consumer, linked to it): the Swap publishes
// and reports the Bypass, as in tests/bypass.
int case_bypass() {
    CHECK_ERR(blasius::get_bypasses(blasius::dense_lp64), status::no_provider);
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, swap_fixture(1, false)));
    void* consumer = dlopen(BYPASS_CONSUMER, RTLD_NOW | RTLD_LOCAL);
    CHECK(consumer != nullptr);
    CHECK_OK(blasius::lookup("cblas_ddot", width::lp64)); // first use: resolves, and scans

    const auto swapped = blasius::set_provider(blasius::dense_lp64, swap_fixture(2, false));
    CHECK(swapped.has_value() && *swapped == status::swapped_with_bypass); // published: not an error
    CHECK(lp64_tag() == 2);
    const auto b = blasius::get_bypasses(blasius::dense_lp64);
    CHECK_OK(b);
    CHECK(b->size() == 1);
    std::printf("bypass: %s -> %s (%zu)\n", (*b)[0].consumer.c_str(), (*b)[0].object.c_str(), (*b)[0].routines);
    CHECK((*b)[0].consumer == BYPASS_CONSUMER && base((*b)[0].object) == base(BYPASS_OBJECT) && (*b)[0].routines == 1);

    CHECK_ERR(blasius::get_bypasses(blasius::dense_ilp64), status::no_provider);
    CHECK_ERR(blasius::get_bypasses(blasius::sparse_lp64), status::bad_value);
    CHECK_ERR(blasius::get_bypasses(blasius::dense_all), status::bad_value);

    // The scan of every module sees this Consumer too, on Linux.
#ifdef __linux__
    const auto all = blasius::scan_bypasses(blasius::dense_lp64);
    CHECK_OK(all);
    CHECK(all->size() == 1 && (*all)[0].consumer == BYPASS_CONSUMER && base((*all)[0].object) == base(BYPASS_OBJECT));
#else
    CHECK_ERR(blasius::scan_bypasses(blasius::dense_lp64), status::unsupported);
#endif
    CHECK_ERR(blasius::scan_bypasses(blasius::sparse_lp64), status::bad_value);
    return 0;
}
#endif

// ---- build info -----------------------------------------------------------------------------------------

/** @brief get_build_info() against the C call it wraps: every field the same. */
bool same_as_c(const blasius::build_info& b) {
    blasius_build_info c{};
    if (blasius_get_build_info(&c) != BLASIUS_STATUS_OK) { return false; }
    return b.lapacke_adapter == (c.lapacke_adapter != 0) && b.adapter_pin_slots == c.adapter_pin_slots &&
        b.adapter_pin_slots_used[0] == c.adapter_pin_slots_used[BLASIUS_WIDTH_LP64] &&
        b.adapter_pin_slots_used[1] == c.adapter_pin_slots_used[BLASIUS_WIDTH_ILP64] && b.adapter_pin_cap == c.adapter_pin_cap;
}

/** @brief The build's CMake configuration, as the C call reports it. */
int case_build_info() {
    const auto b = blasius::get_build_info();
    CHECK_OK(b);
    std::printf("build info: lapacke_adapter %d, adapter_pin_slots %d, used {%d, %d}, cap %d\n", int{b->lapacke_adapter},
                b->adapter_pin_slots, b->pin_slots_used(width::lp64), b->pin_slots_used(width::ilp64), b->adapter_pin_cap);
    CHECK(b->lapacke_adapter == kBuiltAdapter);
    CHECK(b->adapter_pin_slots == kBuiltPinSlots);
    CHECK(b->adapter_pin_cap == (kBuiltAdapter ? 64 : 0));
    CHECK(b->pin_slots_used(width::lp64) == 0 && b->pin_slots_used(width::ilp64) == 0);
    CHECK(same_as_c(*b));
    return 0;
}

#ifdef FORTRAN_PROVIDER_A
// A LAPACKE routine served through the LAPACKE Adapter: reported as such, and
// looked up as the provider's pinned Adapter entry, which does not follow a
// Swap.
int case_adapter() {
    const auto f = fixture(FORTRAN_PROVIDER_A, "fxf_", false);
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, f));
    CHECK_OK(blasius::set_baseline(blasius::dense_lp64, fixture(GAP_BASELINE_LIB, "fxb_", false)));
    using dgesv_t = int(int, int, int, double*, int, int*, double*, int);
    if constexpr (ADAPTER_PIN_SLOTS > 0) {
        const auto fn = blasius::lookup<dgesv_t>("LAPACKE_dgesv", width::lp64);
        CHECK_OK(fn);
        double a[4] = {1.0, 0.0, 0.0, 1.0};
        double b[2] = {1.0, 1.0};
        int ipiv[2] = {};
        CHECK((*fn)(102 /* LAPACK_COL_MAJOR */, 2, 1, a, 2, ipiv, b, 2) == 0 && b[0] == 10.0);
        const auto named = blasius::lookup_named<dgesv_t>(f, width::lp64, "LAPACKE_dgesv");
        CHECK_OK(named);
        CHECK(*named == *fn);
        // One identity, one slot, however often it is looked up.
        const auto info = blasius::get_build_info();
        CHECK_OK(info);
        CHECK(info->pin_slots_used(width::lp64) == 1 && info->pin_slots_used(width::ilp64) == 0);
        CHECK(same_as_c(*info));
    } else { // a BLASIUS_ADAPTER_PIN_SLOTS=0 build has no pinned entries
        CHECK_ERR(blasius::lookup("LAPACKE_dgesv", width::lp64), status::unsupported);
        const auto b = blasius::get_build_info();
        CHECK_OK(b);
        CHECK(b->adapter_pin_slots == 0 && b->pin_slots_used(width::lp64) == 0);
    }
    const auto r = blasius::get_route("LAPACKE_dgesv", width::lp64);
    CHECK_OK(r);
    CHECK(r->route == blasius::route::adapter && eq(r->provider, FORTRAN_PROVIDER_A));
    const auto c = blasius::get_coverage(blasius::dense_lp64);
    CHECK_OK(c);
    std::printf("adapter coverage: %zu routines, %zu native, %zu adapter, %zu gaps\n", c->routine_count, c->native_count, c->adapter_count,
                c->gaps.size());
    CHECK(c->adapter_count > 0 && c->native_count + c->adapter_count + c->gaps.size() == c->routine_count);
    return 0;
}
#endif

// ---- eager load ---------------------------------------------------------------------------------------

void expect_inactive(blasius::slot s) {
    const auto i = info(s);
    CHECK(!i.active && i.swap_count == 0);
}

int case_load_all() {
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, swap_fixture(1, false)));
    CHECK_OK(blasius::set_baseline(blasius::dense_lp64, fixture(GAP_BASELINE_LIB, "fxb_", false)));
    CHECK_OK(blasius::set_provider(blasius::dense_ilp64, fixture("/nonexistent/libblasius_no_such_provider.so", "fx_", true)));
    CHECK_OK(blasius::set_provider(blasius::sparse_ilp64, {.name = "no_such_sparse_provider"}));
    expect_inactive(blasius::dense_lp64);

    const auto st = blasius::load_all();
    CHECK_OK(st);
    for (const auto& e : *st) {
        std::printf("load_all: slot %d -> %s\n", static_cast<int>(e.slot), wrapper_test::name(e.status).c_str());
    }
    CHECK(st->size() == 3);
    CHECK((*st)[0].slot == blasius::dense_lp64 && (*st)[0].status == status::ok);
    CHECK((*st)[1].slot == blasius::dense_ilp64 && (*st)[1].status == status::library_not_found);
    CHECK((*st)[2].slot == blasius::sparse_ilp64 && (*st)[2].status == status::library_not_found);

    // Configured Slots are open; the rest are not.
    auto i = info(blasius::dense_lp64);
    CHECK(i.active && eq(i.library_path, SWAP_PROVIDER_A));
    i = info(blasius::dense_ilp64);
    CHECK(i.last_failure_status == status::library_not_found); // fell back, as a first call would
    i = info(blasius::sparse_ilp64);
    CHECK(i.active && eq(i.provider_name, "reference"));
    expect_inactive(blasius::sparse_lp64);

    // Its Baseline provider is open: coverage needs no other open for a Gap.
    const auto c = blasius::get_coverage(blasius::dense_lp64);
    CHECK_OK(c);
    CHECK(eq(c->baseline_provider, GAP_BASELINE_LIB));

    // Again: every Slot has resolved, so each is reported as its first use
    // left it (open, the fallbacks included), and A still serves. Dense ILP64
    // fell back to the Shipped baseline; a build without one has nothing there.
    const auto again = blasius::load_all();
    CHECK_OK(again);
    CHECK(again->size() == 3);
    for (const auto& e : *again) {
        std::printf("load_all again: slot %d -> %s\n", static_cast<int>(e.slot), wrapper_test::name(e.status).c_str());
        const bool open = TEST_SHIPPED_BASELINE != 0 || e.slot != blasius::dense_ilp64;
        CHECK(e.status == (open ? status::ok : status::library_not_found));
    }
    CHECK(lp64_tag() == 1);
    return 0;
}

// Nothing configured: nothing to open.
int case_load_none() {
    const auto st = blasius::load_all();
    CHECK_OK(st);
    CHECK(st->empty());
    expect_inactive(blasius::dense_lp64);
    expect_inactive(blasius::dense_ilp64);
    expect_inactive(blasius::sparse_lp64);
    expect_inactive(blasius::sparse_ilp64);
    return 0;
}

// ---- thread endpoint -----------------------------------------------------------------------------------

int case_threads() {
    CHECK_ERR(blasius::set_num_threads(-1), status::bad_value);
    auto p = blasius::explain(field::threads, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(eq(p->value, "(unset)"));

    // Before any provider: recorded, and applied at the Swap's prepare.
    CHECK_OK(blasius::set_num_threads(3));
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, swap_fixture(1, false)));
    CHECK(lp64_tag() == 1);
    CHECK(blasius::get_num_threads() == 3);

    // After: applied now. Still the Application override of `threads`.
    CHECK_OK(blasius::set_num_threads(5));
    CHECK(blasius::get_num_threads() == 5);
    p = blasius::explain(field::threads, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(eq(p->value, "5") && p->source == source::application);

    // The per-width thread-control kind is in introspection.
    CHECK(info(blasius::dense_lp64).thread_control == blasius::thread_control::openblas);

    CHECK(blasius::version() == blasius_version() && blasius::version().find('.') != std::string_view::npos);
    return 0;
}

// Every Active provider lacks a control API: recorded, but unsupported.
int case_threads_unsupported() {
    CHECK_OK(blasius::set_provider(blasius::dense_lp64, fixture(COVERAGE_PROVIDER, "fxc_", false)));
    CHECK_OK(blasius::lookup("cblas_dgemm", width::lp64));
    CHECK(info(blasius::dense_lp64).thread_control == blasius::thread_control::none);
    CHECK_ERR(blasius::set_num_threads(2), status::unsupported);
    const auto p = blasius::explain(field::threads, blasius::dense_lp64);
    CHECK_OK(p);
    CHECK(eq(p->value, "2") && p->source == source::application);
    CHECK(blasius::get_num_threads() == 2);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    wrapper_test::clean_environment();
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <case>\n", argv[0]);
        return 2;
    }
    const std::string_view c = argv[1];
    if (c == "introspect") { return case_introspect(); }
    if (c == "build_info") { return case_build_info(); }
    if (c == "lookup") { return case_lookup(); }
    if (c == "named") { return case_named(); }
    if (c == "raw") { return case_raw(); }
    if (c == "coverage") { return case_coverage(); }
#ifdef BYPASS_CONSUMER
    if (c == "bypass") { return case_bypass(); }
#endif
#ifdef FORTRAN_PROVIDER_A
    if (c == "adapter") { return case_adapter(); }
#endif
    if (c == "load_all") { return case_load_all(); }
    if (c == "load_none") { return case_load_none(); }
    if (c == "threads") { return case_threads(); }
    if (c == "threads_unsupported") { return case_threads_unsupported(); }
    std::fprintf(stderr, "unknown case '%s'\n", argv[1]);
    return 2;
}
