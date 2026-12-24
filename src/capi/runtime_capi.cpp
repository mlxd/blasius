// SPDX-License-Identifier: Apache-2.0
/**
 * @file runtime_capi.cpp
 * @brief The run-time half of the C ABI (blasius/blasius_runtime.h) over
 *        DispatchTable, SparseSlots and Configuration: per-Slot
 *        introspection, the three lookups, coverage, the eager load and
 *        build info.
 *
 * Every exported function validates the C input and runs inside
 * capi::guarded, so that no exception crosses the ABI. Strings and
 * arrays land in the caller's buffer, laid out as blasius_explain lays
 * out its own (capi::StringWriter, capi::placeArray).
 */
#include <string>
#include <string_view>
#include <vector>

#include "blasius/blasius_runtime.h"
#include "c_enum.hpp"
#include "capi_support.hpp"
#include "configuration.hpp"
#include "dispatch_table.hpp"
#include "lapacke_route.hpp"
#include "provider_spec.hpp"
#include "routine_index.hpp"
#include "sparse_slots.hpp"
#include "static_registry.hpp"

namespace cfg = blasius::config;
using blasius::Configuration;
using blasius::DispatchTable;
using blasius::Status;
using blasius::capi::arrayBytes;
using blasius::capi::guarded;
using blasius::capi::placeArray;
using blasius::capi::StringWriter;
using blasius::capi::toC;

namespace {

using blasius::capi::toC; // beside the overloads below

using blasius::c_value;

// A C enum argument arrives here as the int the caller passed (c_value),
// so each helper below range-checks an int, never an out-of-range enum.

/** @brief A C width as the internal one; false for a value no call accepts. */
bool toWidth(int w, cfg::IndexWidth& out) {
    switch (w) {
        case BLASIUS_WIDTH_LP64: out = cfg::IndexWidth::LP64; return true;
        case BLASIUS_WIDTH_ILP64: out = cfg::IndexWidth::ILP64; return true;
        default: return false;
    }
}

/** @brief One Slot (not _ALL): its Surface and index width. */
bool toOneSlot(int v, cfg::surface& surf, cfg::IndexWidth& width) {
    if (v < BLASIUS_DENSE_LP64 || v > BLASIUS_SPARSE_ALL) { return false; }
    const auto slot = static_cast<cfg::slot>(v);
    if (cfg::is_all(slot)) { return false; }
    surf = cfg::surface_of(slot);
    width = cfg::width_of(slot) == cfg::width::ilp64 ? cfg::IndexWidth::ILP64 : cfg::IndexWidth::LP64;
    return true;
}

/** @brief A thread-control kind as the C enum. */
blasius_thread_control toC(blasius::ThreadControlKind k) {
    switch (k) {
        case blasius::ThreadControlKind::Unknown: return BLASIUS_THREAD_CONTROL_UNKNOWN;
        case blasius::ThreadControlKind::None: return BLASIUS_THREAD_CONTROL_NONE;
        case blasius::ThreadControlKind::OpenBLAS: return BLASIUS_THREAD_CONTROL_OPENBLAS;
        case blasius::ThreadControlKind::MKL: return BLASIUS_THREAD_CONTROL_MKL;
        case blasius::ThreadControlKind::OpenMP: return BLASIUS_THREAD_CONTROL_OPENMP;
        case blasius::ThreadControlKind::Aocl: return BLASIUS_THREAD_CONTROL_AOCL;
        case blasius::ThreadControlKind::Accelerate: return BLASIUS_THREAD_CONTROL_ACCELERATE;
    }
    return BLASIUS_THREAD_CONTROL_UNKNOWN;
}

/** @brief What a provider does with the requested count, as the C enum. */
blasius_thread_control_kind toC(blasius::ThreadControlMode m) {
    switch (m) {
        case blasius::ThreadControlMode::None: return BLASIUS_THREAD_CONTROL_KIND_NONE;
        case blasius::ThreadControlMode::Count: return BLASIUS_THREAD_CONTROL_KIND_COUNT;
        case blasius::ThreadControlMode::OnOff: return BLASIUS_THREAD_CONTROL_KIND_ON_OFF;
    }
    return BLASIUS_THREAD_CONTROL_KIND_NONE;
}

/** @brief A Binding mode as the C enum. */
blasius_binding toC(blasius::BindingMode m) {
    switch (m) {
        case blasius::BindingMode::RuntimeLoad: return BLASIUS_BINDING_RUNTIME_LOAD;
        case blasius::BindingMode::DynamicLink: return BLASIUS_BINDING_DYNAMIC_LINK;
        case blasius::BindingMode::StaticLink: return BLASIUS_BINDING_STATIC_LINK;
        case blasius::BindingMode::Preload: return BLASIUS_BINDING_PRELOAD;
    }
    return BLASIUS_BINDING_UNSET;
}

/** @brief A route as the C enum. */
blasius_route toC(blasius::Route r) {
    switch (r) {
        case blasius::Route::Native: return BLASIUS_ROUTE_NATIVE;
        case blasius::Route::Adapter: return BLASIUS_ROUTE_ADAPTER;
        case blasius::Route::GapBaseline: return BLASIUS_ROUTE_GAP_BASELINE;
        case blasius::Route::BaselineAdapter: return BLASIUS_ROUTE_BASELINE_ADAPTER;
        case blasius::Route::Unserved: return BLASIUS_ROUTE_UNSERVED;
    }
    return BLASIUS_ROUTE_UNSERVED;
}

/**
 * @brief The size check every buffer-filling call makes: `need` bytes, reported through `needed`.
 */
bool fits(size_t need, const void* buf, size_t cap, size_t* needed) {
    if (needed != nullptr) { *needed = need; }
    return cap >= need && (need == 0 || buf != nullptr);
}

// ---- introspection -----------------------------------------------------------

/** @brief A Slot's report with its strings still owned, before they go to the buffer. */
struct SlotStrings {
    blasius_slot_info info{};
    std::string provider_name;
    std::string library_path;
    std::string prefix;
    std::string suffix;
    std::string serving_runtime;
    bool mangling{false}; /**< prefix and suffix are reported (an active dense Slot) */
    std::string last_failure;
};

/** @brief A dense Slot's introspection, with the strings the C struct will point at. */
SlotStrings denseSlot(cfg::IndexWidth width) {
    const auto s = DispatchTable::instance().slotInfo(width);
    SlotStrings r;
    r.info.swap_count = s.swap_count;
    r.info.last_failure_status = toC(s.last_failure_status);
    r.last_failure = s.last_failure;
    r.info.thread_control = toC(s.thread_control);
    r.info.control_kind = toC(s.thread_control_mode);
    r.serving_runtime = s.serving_runtime;
    if (!s.active) { return r; }
    r.info.active = 1;
    r.info.binding = toC(s.binding_mode);
    r.info.backend = BLASIUS_BACKEND_CPU; // the only Backend of a dense provider
    r.info.isolation = blasius_isolation_report{
        .primed = s.isolation.primed ? 1 : 0,
        .rebound = s.isolation.rebound ? 1 : 0,
        .initialised = s.isolation.initialised ? 1 : 0,
        .prepare_ns = s.isolation.prepare_ns,
    };
    r.provider_name = s.provider_name;
    r.library_path = s.library_path;
    r.prefix = s.prefix;
    r.suffix = s.suffix;
    r.mangling = true;
    return r;
}

/** @brief A sparse Slot's introspection, with the strings the C struct will point at. */
SlotStrings sparseSlot(cfg::IndexWidth width) {
    const auto s = blasius::sparse::SparseSlots::instance().slotInfo(width);
    SlotStrings r;
    r.info.swap_count = s.swap_count;
    r.info.last_failure_status = BLASIUS_STATUS_OK;
    if (!s.active) { return r; }
    r.info.active = 1;
    r.info.backend = s.backend;
    r.provider_name = s.provider_name;
    r.library_path = s.library_path;
    return r;
}

/** @brief Write a Slot's introspection into the caller's buffer (the buffer protocol). */
blasius_status writeSlot(const SlotStrings& r, blasius_slot_info* out, void* buf, size_t cap, size_t* needed) {
    const bool active = r.info.active != 0;
    const size_t need = StringWriter::bytes(r.provider_name, active) + StringWriter::bytes(r.library_path) +
        StringWriter::bytes(r.prefix, r.mangling) + StringWriter::bytes(r.suffix, r.mangling) + StringWriter::bytes(r.last_failure) +
        StringWriter::bytes(r.serving_runtime);
    if (!fits(need, buf, cap, needed)) { return BLASIUS_STATUS_BUFFER_TOO_SMALL; }
    StringWriter w{static_cast<char*>(buf)};
    *out = r.info;
    out->provider_name = w.put(r.provider_name, active);
    out->library_path = w.put(r.library_path);
    out->prefix = r.mangling ? w.put(r.prefix, true) : nullptr;
    out->suffix = r.mangling ? w.put(r.suffix, true) : nullptr;
    out->last_failure = w.put(r.last_failure);
    out->serving_runtime = w.put(r.serving_runtime);
    return BLASIUS_STATUS_OK;
}

// ---- lookups -------------------------------------------------------------------

/** @brief A lookup's result as the C status and function pointer. */
blasius_status lookupResult(const blasius::Lookup& l, void (**fn)()) {
    if (!blasius::ok(l.status)) { return toC(l.status); }
    if (l.fn == nullptr) { return BLASIUS_STATUS_SYMBOL_NOT_FOUND; }
    // A data pointer from dlsym to a function pointer: POSIX guarantees it.
    *fn = reinterpret_cast<void (*)()>(
        l.fn); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): dlsym result to a function pointer, as POSIX allows
    return BLASIUS_STATUS_OK;
}

/** @brief A canonical name of a dispatched dense routine. */
bool isRoutine(const char* routine) { return routine != nullptr && blasius::detail::findDenseRoutine(routine).has_value(); }

// ---- coverage --------------------------------------------------------------------

/** @brief Write one routine's route into the caller's buffer. */
blasius_status writeRoute(const blasius::RoutineRoute& r, blasius_routine_route* out, void* buf, size_t cap, size_t* needed) {
    const size_t need = StringWriter::bytes(r.routine, true) + StringWriter::bytes(r.provider);
    if (!fits(need, buf, cap, needed)) { return BLASIUS_STATUS_BUFFER_TOO_SMALL; }
    StringWriter w{static_cast<char*>(buf)};
    out->routine = w.put(r.routine, true);
    out->route = toC(r.route);
    out->provider = w.put(r.provider);
    return BLASIUS_STATUS_OK;
}

/** @brief Write a coverage report into the caller's buffer. */
blasius_status writeCoverage(const blasius::CoverageReport& r, blasius_coverage* out, void* buf, size_t cap, size_t* needed) {
    const size_t n = r.gaps.size();
    // A Gap's provider is the Baseline provider: its path is written once and shared.
    const auto shared = [&](const blasius::RoutineRoute& g) { return !g.provider.empty() && g.provider == r.baseline_provider; };
    size_t need =
        arrayBytes<blasius_routine_route>(n) + StringWriter::bytes(r.active_provider, true) + StringWriter::bytes(r.baseline_provider);
    for (const auto& g : r.gaps) {
        need += StringWriter::bytes(g.routine, true) + (shared(g) ? 0 : StringWriter::bytes(g.provider));
    }
    if (needed != nullptr) { *needed = need; }
    if (buf == nullptr || cap < need) { return BLASIUS_STATUS_BUFFER_TOO_SMALL; }

    char* strings = nullptr;
    auto* gaps = placeArray<blasius_routine_route>(buf, cap, n, strings);
    if (gaps == nullptr) { return BLASIUS_STATUS_INTERNAL_ERROR; } // within the padding counted above: never
    StringWriter w{strings};
    out->active_provider = w.put(r.active_provider, true);
    out->baseline_provider = w.put(r.baseline_provider);
    for (size_t i = 0; i < n; ++i) {
        const auto& g = r.gaps[i];
        auto* d = new (gaps + i) blasius_routine_route{};
        d->routine = w.put(g.routine, true);
        d->route = toC(g.route);
        d->provider = shared(g) ? out->baseline_provider : w.put(g.provider);
    }
    out->routine_count = r.routine_count;
    out->native_count = r.native_count;
    out->adapter_count = r.adapter_count;
    out->gaps = n == 0 ? nullptr : gaps;
    out->n_gaps = n;
    return BLASIUS_STATUS_OK;
}

// ---- Bypass ----------------------------------------------------------------------

blasius_status writeBypasses(const std::vector<blasius::BypassEntry>& list, blasius_bypass_report* out, void* buf, size_t cap,
                             size_t* needed) {
    const size_t n = list.size();
    size_t need = n == 0 ? 0 : arrayBytes<blasius_bypass>(n);
    for (const auto& b : list) {
        need += StringWriter::bytes(b.consumer, true) + StringWriter::bytes(b.object, true);
    }
    if (!fits(need, buf, cap, needed)) { return BLASIUS_STATUS_BUFFER_TOO_SMALL; }
    if (n == 0) { return BLASIUS_STATUS_OK; }
    char* strings = nullptr;
    auto* entries = placeArray<blasius_bypass>(buf, cap, n, strings);
    if (entries == nullptr) { return BLASIUS_STATUS_INTERNAL_ERROR; } // within the padding counted above: never
    StringWriter w{strings};
    for (size_t i = 0; i < n; ++i) {
        auto* d = new (entries + i) blasius_bypass{};
        d->consumer = w.put(list[i].consumer, true);
        d->object = w.put(list[i].object, true);
        d->routines = list[i].routines;
    }
    out->bypasses = entries;
    out->n_bypasses = n;
    return BLASIUS_STATUS_OK;
}

/** @brief Run `f`, zeroing `*out` on any result but OK (and `*needed` up front). */
template <class Out, class F>
blasius_status filling(Out* out, size_t* needed, F&& f) {
    if (needed != nullptr) { *needed = 0; }
    if (out == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
    *out = Out{};
    const auto st = guarded(std::forward<F>(f));
    if (st != BLASIUS_STATUS_OK) { *out = Out{}; }
    return st;
}

/** @brief The same for a lookup's function pointer. */
template <class F>
blasius_status pointing(void (**fn)(), F&& f) {
    if (fn == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
    *fn = nullptr;
    const auto st = guarded(std::forward<F>(f));
    if (st != BLASIUS_STATUS_OK) { *fn = nullptr; }
    return st;
}

} // namespace

extern "C" {

blasius_status blasius_get_slot_info(blasius_slot slot, blasius_slot_info* out, void* buf, size_t cap, size_t* needed) {
    return filling(out, needed, [&]() -> blasius_status {
        cfg::surface surf{};
        cfg::IndexWidth width{};
        if (!toOneSlot(c_value(slot), surf, width)) { return BLASIUS_STATUS_BAD_VALUE; }
        return writeSlot(surf == cfg::surface::dense ? denseSlot(width) : sparseSlot(width), out, buf, cap, needed);
    });
}

blasius_status blasius_lookup(const char* routine, blasius_width width, void (**fn)()) {
    return pointing(fn, [&]() -> blasius_status {
        cfg::IndexWidth w{};
        if (!toWidth(c_value(width), w) || !isRoutine(routine)) { return BLASIUS_STATUS_BAD_VALUE; }
        return lookupResult(DispatchTable::instance().lookup(routine, w), fn);
    });
}

blasius_status blasius_lookup_raw(const char* symbol, blasius_width width, void (**fn)()) {
    return pointing(fn, [&]() -> blasius_status {
        cfg::IndexWidth w{};
        if (!toWidth(c_value(width), w) || symbol == nullptr || *symbol == '\0') { return BLASIUS_STATUS_BAD_VALUE; }
        return lookupResult(DispatchTable::instance().lookupRaw(symbol, w), fn);
    });
}

blasius_status blasius_lookup_named(const blasius_provider_spec* spec, blasius_width width, const char* routine, void (**fn)()) {
    return pointing(fn, [&]() -> blasius_status {
        cfg::IndexWidth w{};
        if (!toWidth(c_value(width), w) || spec == nullptr || !isRoutine(routine)) { return BLASIUS_STATUS_BAD_VALUE; }
        const auto rw = blasius::detail::resolverWidth(w);
        // Validated as a request for the Slot would be, and a word's preset
        // filled in; nothing is recorded.
        const auto choice = Configuration::instance().resolver().preview(cfg::field::provider, cfg::make_slot(cfg::surface::dense, rw), rw,
                                                                         blasius::from_c(*spec));
        if (!choice) { return toC(choice.error()); }
        if (choice->is_auto) { return BLASIUS_STATUS_UNSUPPORTED; }
        return lookupResult(DispatchTable::instance().lookupNamed(*choice, w, routine), fn);
    });
}

blasius_status blasius_get_coverage(blasius_slot slot, blasius_coverage* out, void* buf, size_t cap, size_t* needed) {
    return filling(out, needed, [&]() -> blasius_status {
        cfg::surface surf{};
        cfg::IndexWidth width{};
        if (!toOneSlot(c_value(slot), surf, width) || surf != cfg::surface::dense) { return BLASIUS_STATUS_BAD_VALUE; }
        const auto report = DispatchTable::instance().coverage(width);
        if (!report.active) { return BLASIUS_STATUS_NO_PROVIDER; }
        return writeCoverage(report, out, buf, cap, needed);
    });
}

blasius_status blasius_get_route(const char* routine, blasius_width width, blasius_routine_route* out, void* buf, size_t cap,
                                 size_t* needed) {
    return filling(out, needed, [&]() -> blasius_status {
        cfg::IndexWidth w{};
        if (!toWidth(c_value(width), w) || routine == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
        auto& table = DispatchTable::instance();
        // routeOf says Unserved for an empty Slot; this ABI says it has not resolved.
        if (!table.hasProvider(w)) { return isRoutine(routine) ? BLASIUS_STATUS_NO_PROVIDER : BLASIUS_STATUS_BAD_VALUE; }
        // A published Slot never empties again (only a test reset unpublishes).
        const auto route = table.routeOf(routine, w);
        if (!route) { return BLASIUS_STATUS_BAD_VALUE; }
        return writeRoute(*route, out, buf, cap, needed);
    });
}

blasius_status blasius_get_bypasses(blasius_slot slot, blasius_bypass_report* out, void* buf, size_t cap, size_t* needed) {
    return filling(out, needed, [&]() -> blasius_status {
        cfg::surface surf{};
        cfg::IndexWidth width{};
        if (!toOneSlot(c_value(slot), surf, width) || surf != cfg::surface::dense) { return BLASIUS_STATUS_BAD_VALUE; }
        // One read under the Slot's lock: the list and the publish it came from.
        const auto info = DispatchTable::instance().slotInfo(width);
        if (info.swap_count == 0) { return BLASIUS_STATUS_NO_PROVIDER; }
        return writeBypasses(info.bypasses, out, buf, cap, needed);
    });
}

blasius_status blasius_scan_bypasses(blasius_slot slot, blasius_bypass_report* out, void* buf, size_t cap, size_t* needed) {
    return filling(out, needed, [&]() -> blasius_status {
        cfg::surface surf{};
        cfg::IndexWidth width{};
        if (!toOneSlot(c_value(slot), surf, width) || surf != cfg::surface::dense) { return BLASIUS_STATUS_BAD_VALUE; }
        const auto found = blasius::detail::bypassesOfAllModules(width);
        if (!found) { return BLASIUS_STATUS_UNSUPPORTED; }
        return writeBypasses(*found, out, buf, cap, needed);
    });
}

blasius_status blasius_load_all(blasius_slot_status* out, size_t cap, size_t* needed) {
    if (needed != nullptr) { *needed = 0; }
    return guarded([&]() -> blasius_status {
        auto& conf = Configuration::instance();
        conf.firstUse(); // a BLASius call like any other: the process-wide fields freeze
        const auto slots = conf.configuredSlots();
        if (needed != nullptr) { *needed = slots.size(); }
        if (cap < slots.size()) { return BLASIUS_STATUS_BUFFER_TOO_SMALL; }
        if (out == nullptr && cap != 0) { return BLASIUS_STATUS_BAD_VALUE; }
        const auto loaded = conf.load(slots);
        for (size_t i = 0; out != nullptr && i < loaded.size(); ++i) {
            out[i] = blasius_slot_status{.slot = static_cast<blasius_slot>(loaded[i].slot), .status = toC(loaded[i].status)};
        }
        return BLASIUS_STATUS_OK;
    });
}

blasius_status blasius_register_provider(const char* name, blasius_width width, const char* prefix, const char* suffix,
                                         const blasius_symbol* table, size_t count, const void* object) {
    // May run before libblasius's own static initialisers (a constructor in a
    // static link): it touches nothing but the registry, which builds itself.
    return guarded([&]() -> blasius_status {
        cfg::IndexWidth w{};
        if (name == nullptr || !toWidth(c_value(width), w) || (table == nullptr && count != 0)) { return BLASIUS_STATUS_BAD_VALUE; }
        const std::string_view word{name};
        // A provider word, and not one with '@': that form is BLASius's name
        // for a later duplicate.
        if (!blasius::is_provider_word(word) || word.find('@') != std::string_view::npos || word == "auto") {
            return BLASIUS_STATUS_BAD_VALUE;
        }
        for (size_t i = 0; i < count; ++i) {
            if (table[i].name == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
        }
        (void)blasius::providers::registerProvider({
            .word = word,
            .width = w,
            .prefix = prefix != nullptr ? std::string_view{prefix} : std::string_view{},
            .suffix = suffix != nullptr ? std::string_view{suffix} : std::string_view{},
            .table = table,
            .count = count,
            .object = object,
        });
        return BLASIUS_STATUS_OK;
    });
}

blasius_status blasius_get_build_info(blasius_build_info* out) {
    if (out == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
    namespace d = blasius::detail;
    // Plain reads of build constants and two atomic loads: nothing here can
    // throw or wait on a lookup.
    *out = blasius_build_info{
        .lapacke_adapter = d::adapterBuilt() ? 1 : 0,
        .adapter_pin_slots = d::adapterPinSlots(),
        .adapter_pin_slots_used = {d::adapterPinSlotsUsed(cfg::IndexWidth::LP64), d::adapterPinSlotsUsed(cfg::IndexWidth::ILP64)},
        .adapter_pin_cap = d::adapterPinSlotCapacity(),
    };
    return BLASIUS_STATUS_OK;
}

} // extern "C"
