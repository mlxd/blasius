// SPDX-License-Identifier: Apache-2.0
/**
 * @file config_capi.cpp
 * @brief The configuration half of the C ABI (blasius/blasius_config.h) over
 *        Configuration and the resolver.
 *
 * Each exported function takes its caller's return address itself
 * (dladdr names the calling object, ADR 0004), validates the C input,
 * and runs inside capi::guarded so that no exception crosses the ABI.
 */
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <vector>

#include "blasius/blasius_config.h"
#include "c_enum.hpp"
#include "capi_support.hpp"
#include "compiler.hpp"
#include "configuration.hpp"
#include "logging.hpp"

namespace cfg = blasius::config;
using blasius::Configuration;
using blasius::capi::guarded;
using blasius::capi::requestCaller;
using blasius::capi::toC;

static_assert(BLASIUS_DENSE_LP64 == static_cast<int>(cfg::slot::dense_lp64) &&
              BLASIUS_DENSE_ILP64 == static_cast<int>(cfg::slot::dense_ilp64) &&
              BLASIUS_DENSE_ALL == static_cast<int>(cfg::slot::dense_all) &&
              BLASIUS_SPARSE_LP64 == static_cast<int>(cfg::slot::sparse_lp64) &&
              BLASIUS_SPARSE_ILP64 == static_cast<int>(cfg::slot::sparse_ilp64) &&
              BLASIUS_SPARSE_ALL == static_cast<int>(cfg::slot::sparse_all));
static_assert(BLASIUS_FIELD_PROVIDER == static_cast<int>(cfg::field::provider) &&
              BLASIUS_FIELD_BASELINE == static_cast<int>(cfg::field::baseline) &&
              BLASIUS_FIELD_AUTO_ORDER == static_cast<int>(cfg::field::auto_order) &&
              BLASIUS_FIELD_THREADS == static_cast<int>(cfg::field::threads) &&
              BLASIUS_FIELD_ON_MISSING == static_cast<int>(cfg::field::on_missing) &&
              BLASIUS_FIELD_NANCHECK == static_cast<int>(cfg::field::nancheck) &&
              BLASIUS_FIELD_ROW_MAJOR == static_cast<int>(cfg::field::row_major) &&
              BLASIUS_FIELD_LOAD == static_cast<int>(cfg::field::load) && BLASIUS_FIELD_LOG == static_cast<int>(cfg::field::log) &&
              BLASIUS_FIELD_PRELOAD == static_cast<int>(cfg::field::preload) &&
              BLASIUS_FIELD_DEFAULT_WIDTH == static_cast<int>(cfg::field::default_width) &&
              BLASIUS_FIELD_ADAPTER_PIN_LIBS == static_cast<int>(cfg::field::adapter_pin_libs) &&
              BLASIUS_FIELD_SPARSE_ON_MISSING == static_cast<int>(cfg::field::sparse_on_missing) &&
              BLASIUS_FIELD_FORTRAN_UNSERVED == static_cast<int>(cfg::field::fortran_unserved));
static_assert(BLASIUS_SPARSE_ON_MISSING_BASELINE == static_cast<int>(cfg::sparse_on_missing::baseline) &&
              BLASIUS_SPARSE_ON_MISSING_ABORT == static_cast<int>(cfg::sparse_on_missing::abort) &&
              BLASIUS_SPARSE_ON_MISSING_STATUS == static_cast<int>(cfg::sparse_on_missing::status));
static_assert(BLASIUS_FORTRAN_UNSERVED_INFO == static_cast<int>(cfg::fortran_unserved::info) &&
              BLASIUS_FORTRAN_UNSERVED_ABORT == static_cast<int>(cfg::fortran_unserved::abort));
static_assert(BLASIUS_SOURCE_APPLICATION == static_cast<int>(cfg::source::application) &&
              BLASIUS_SOURCE_ENV == static_cast<int>(cfg::source::env) && BLASIUS_SOURCE_FILE == static_cast<int>(cfg::source::file) &&
              BLASIUS_SOURCE_CONSUMER_DEFAULT == static_cast<int>(cfg::source::consumer_default) &&
              BLASIUS_SOURCE_DEFAULT_SEARCH == static_cast<int>(cfg::source::default_search) &&
              BLASIUS_SOURCE_AUTO == static_cast<int>(cfg::source::auto_));
static_assert(BLASIUS_SHADOW_LOWER_TIER == static_cast<int>(cfg::shadowed_request::reason::lower_tier) &&
              BLASIUS_SHADOW_CONFLICT == static_cast<int>(cfg::shadowed_request::reason::conflict) &&
              BLASIUS_SHADOW_LATE == static_cast<int>(cfg::shadowed_request::reason::late) &&
              BLASIUS_SHADOW_REJECTED == static_cast<int>(cfg::shadowed_request::reason::rejected));
static_assert(BLASIUS_PRELOAD_NAMED == cfg::preload_named && BLASIUS_PRELOAD_GLOBAL == cfg::preload_global);

namespace {

constexpr auto kApp = cfg::tier::application;
constexpr auto kConsumer = cfg::tier::consumer_default;

using blasius::c_value;

// A C enum argument arrives here as the int the caller passed (c_value),
// so each helper below range-checks an int, never an out-of-range enum.

/** @brief A C Slot as the resolver's; false for a value no call accepts. */
bool toSlot(int v, cfg::slot& out) {
    if (v < BLASIUS_DENSE_LP64 || v > BLASIUS_SPARSE_ALL) { return false; }
    out = static_cast<cfg::slot>(v);
    return true;
}

/** @brief A resolver outcome as the C status. */
blasius_status outcomeOf(const cfg::outcome& o) { return toC(o.code); }

// ---- per-Slot fields -------------------------------------------------------

/** @brief blasius_set_provider() / blasius_default_provider(), by tier: validate, then record (or Swap). */
blasius_status provider(cfg::tier t, int slot, const blasius_provider_spec* spec, const void* ra) {
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        cfg::slot s{};
        if (!toSlot(slot, s) || spec == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
        const auto r = Configuration::instance().provider(t, s, blasius::from_c(*spec), who);
        // A Swap that failed keeps the old provider and reports why; one that
        // published reports Ok or SwappedWithBypass.
        if (r.swap_attempted && !blasius::ok(r.swap)) { return toC(r.swap); }
        if (r.code != blasius::status::ok) { return toC(r.code); }
        return r.swap_attempted ? toC(r.swap) : BLASIUS_STATUS_OK;
    });
}

/** @brief blasius_set_baseline() / blasius_default_baseline(), by tier. */
blasius_status baseline(cfg::tier t, int slot, const blasius_provider_spec* spec, const void* ra) {
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        cfg::slot s{};
        if (!toSlot(slot, s) || spec == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
        return outcomeOf(Configuration::instance().baseline(t, s, blasius::from_c(*spec), who));
    });
}

/** @brief blasius_set_auto_order() / blasius_default_auto_order(), by tier. */
blasius_status autoOrder(cfg::tier t, int slot, const char* const* words, size_t n, const void* ra) {
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        cfg::slot s{};
        if (!toSlot(slot, s) || (words == nullptr && n != 0)) { return BLASIUS_STATUS_BAD_VALUE; }
        std::vector<std::string_view> order;
        order.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            if (words[i] == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
            order.emplace_back(words[i]);
        }
        return outcomeOf(Configuration::instance().resolver().auto_order(t, s, order, who));
    });
}

// ---- process-wide fields ---------------------------------------------------

/** @brief blasius_set_threads() / blasius_default_threads(), by tier. */
blasius_status threads(cfg::tier t, int n, const void* ra) {
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        if (n < 0) { return BLASIUS_STATUS_BAD_VALUE; }
        return outcomeOf(Configuration::instance().threads(t, n, who));
    });
}

/** @brief blasius_set_on_missing() / blasius_default_on_missing(), by tier. */
blasius_status onMissing(cfg::tier t, int v, const void* ra) {
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        if (v != BLASIUS_ON_MISSING_BASELINE && v != BLASIUS_ON_MISSING_ABORT) { return BLASIUS_STATUS_BAD_VALUE; }
        return outcomeOf(Configuration::instance().onMissing(
            t, v == BLASIUS_ON_MISSING_ABORT ? cfg::on_missing::abort : cfg::on_missing::baseline, who));
    });
}

/** @brief blasius_set_sparse_on_missing() / blasius_default_sparse_on_missing(), by tier. */
blasius_status sparseOnMissing(cfg::tier t, int v, const void* ra) {
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        if (v < BLASIUS_SPARSE_ON_MISSING_BASELINE || v > BLASIUS_SPARSE_ON_MISSING_STATUS) { return BLASIUS_STATUS_BAD_VALUE; }
        return outcomeOf(Configuration::instance().sparseOnMissing(t, static_cast<cfg::sparse_on_missing>(v), who));
    });
}

/** @brief blasius_set_fortran_unserved() / blasius_default_fortran_unserved(), by tier. */
blasius_status fortranUnserved(cfg::tier t, int v, const void* ra) {
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        if (v != BLASIUS_FORTRAN_UNSERVED_INFO && v != BLASIUS_FORTRAN_UNSERVED_ABORT) { return BLASIUS_STATUS_BAD_VALUE; }
        return outcomeOf(Configuration::instance().fortranUnserved(t, static_cast<cfg::fortran_unserved>(v), who));
    });
}

/** @brief blasius_set_nancheck() / blasius_default_nancheck(), by tier. */
blasius_status nancheck(cfg::tier t, int v, const void* ra) {
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        if (v != BLASIUS_NANCHECK_ON && v != BLASIUS_NANCHECK_OFF) { return BLASIUS_STATUS_BAD_VALUE; }
        return outcomeOf(
            Configuration::instance().resolver().nancheck(t, v == BLASIUS_NANCHECK_ON ? cfg::nancheck::on : cfg::nancheck::off, who));
    });
}

/** @brief blasius_set_row_major() / blasius_default_row_major(), by tier. */
blasius_status rowMajor(cfg::tier t, int v, const void* ra) {
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        if (v != BLASIUS_ROW_MAJOR_EXACT && v != BLASIUS_ROW_MAJOR_FAST) { return BLASIUS_STATUS_BAD_VALUE; }
        return outcomeOf(Configuration::instance().resolver().row_major(
            t, v == BLASIUS_ROW_MAJOR_FAST ? cfg::row_major::fast : cfg::row_major::exact, who));
    });
}

/** @brief blasius_set_load() / blasius_default_load(), by tier. */
blasius_status load(cfg::tier t, int v, const void* ra) {
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        if (v != BLASIUS_LOAD_LAZY && v != BLASIUS_LOAD_EAGER) { return BLASIUS_STATUS_BAD_VALUE; }
        return outcomeOf(Configuration::instance().load(t, v == BLASIUS_LOAD_EAGER ? cfg::load_mode::eager : cfg::load_mode::lazy, who));
    });
}

/** @brief blasius_set_log() / blasius_default_log(), by tier. */
blasius_status log(cfg::tier t, const char* level, const void* ra) {
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        if (level == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
        return outcomeOf(Configuration::instance().log(t, level, who));
    });
}

/** @brief blasius_set_preload() / blasius_default_preload(), by tier. */
blasius_status preload(cfg::tier t, unsigned flags, const void* ra) {
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        if ((flags & ~(static_cast<unsigned>(BLASIUS_PRELOAD_NAMED) | static_cast<unsigned>(BLASIUS_PRELOAD_GLOBAL))) != 0) {
            return BLASIUS_STATUS_BAD_VALUE;
        }
        return outcomeOf(Configuration::instance().preload(t, flags, who));
    });
}

/** @brief blasius_set_adapter_pin_libs() / blasius_default_adapter_pin_libs(), by tier. */
blasius_status adapterPinLibs(cfg::tier t, const char* const* paths, size_t n, const void* ra) {
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        if (paths == nullptr && n != 0) { return BLASIUS_STATUS_BAD_VALUE; }
        std::vector<std::string_view> libs;
        libs.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            if (paths[i] == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
            libs.emplace_back(paths[i]);
        }
        return outcomeOf(Configuration::instance().resolver().adapter_pin_libs(t, libs, who));
    });
}

// ---- log sink ----------------------------------------------------------------

/** @brief blasius_set_log_sink() / blasius_default_log_sink(), by tier. */
blasius_status logSink(blasius::SinkTier t, blasius_log_fn fn, void* user, const void* ra) {
    return guarded([&]() -> blasius_status {
        auto who = requestCaller(ra);
        blasius::setLogSink(t, fn, user, std::move(who.object), std::move(who.file));
        return BLASIUS_STATUS_OK;
    });
}

/**
 * @brief The log sink as blasius_explain reports it: "callback" from the tier that set it (a
 *        Consumer default under an Application override is shadowed), or "stderr", the built-in
 *        default.
 */
cfg::field_report logSinkReport() {
    const auto s = blasius::logSinkReport();
    cfg::field_report r;
    if (!s.application && !s.consumer_default) {
        r.value = "stderr";
        r.prov.src = cfg::source::default_search;
        return r;
    }
    r.value = "callback";
    if (s.application) {
        r.prov.src = cfg::source::application;
        r.prov.caller = {.object = s.application_object, .file = s.application_file};
        if (s.consumer_default) {
            cfg::shadowed_request lost;
            lost.src = cfg::source::consumer_default;
            lost.value = "callback";
            lost.caller = {.object = s.consumer_object, .file = s.consumer_file};
            lost.why = cfg::shadowed_request::reason::lower_tier;
            lost.detail = "outranked by the Application override";
            if (!r.prov.caller.empty()) { lost.detail += " from " + r.prov.caller.describe(); }
            r.prov.shadowed.push_back(std::move(lost));
        }
    } else {
        r.prov.src = cfg::source::consumer_default;
        r.prov.caller = {.object = s.consumer_object, .file = s.consumer_file};
    }
    return r;
}

// ---- provenance --------------------------------------------------------------

using Writer = blasius::capi::StringWriter;

/** @brief Write a field report into the caller's buffer as a blasius_provenance (the buffer protocol). */
blasius_status writeReport(const cfg::field_report& r, blasius_provenance* out, void* buf, size_t cap, size_t* needed) {
    const auto& p = r.prov;
    const size_t n = p.shadowed.size();

    // Worst-case padding, so the size needed does not depend on buf's address.
    size_t need = blasius::capi::arrayBytes<blasius_shadowed>(n);
    need += Writer::bytes(r.value, true) + Writer::bytes(p.caller.object) + Writer::bytes(p.caller.file) + Writer::bytes(p.origin);
    for (const auto& s : p.shadowed) {
        need += Writer::bytes(s.value, true) + Writer::bytes(s.caller.object) + Writer::bytes(s.caller.file) + Writer::bytes(s.origin) +
            Writer::bytes(s.detail);
    }
    if (needed != nullptr) { *needed = need; }
    if (buf == nullptr || cap < need) { return BLASIUS_STATUS_BUFFER_TOO_SMALL; }

    // Within the padding counted above, so it always succeeds.
    char* strings = nullptr;
    auto* shadowed = blasius::capi::placeArray<blasius_shadowed>(buf, cap, n, strings);
    if (shadowed == nullptr) { return BLASIUS_STATUS_INTERNAL_ERROR; }
    Writer w{strings};
    for (size_t i = 0; i < n; ++i) {
        const auto& s = p.shadowed[i];
        auto* d = new (shadowed + i) blasius_shadowed{};
        d->source = static_cast<blasius_source>(s.src);
        d->value = w.put(s.value, true);
        d->caller.object = w.put(s.caller.object);
        d->caller.file = w.put(s.caller.file);
        d->origin = w.put(s.origin);
        d->reason = static_cast<blasius_shadow_reason>(s.why);
        d->detail = w.put(s.detail);
    }
    out->value = w.put(r.value, true);
    out->source = static_cast<blasius_source>(p.src);
    out->caller.object = w.put(p.caller.object);
    out->caller.file = w.put(p.caller.file);
    out->origin = w.put(p.origin);
    out->shadowed = n == 0 ? nullptr : shadowed;
    out->n_shadowed = n;
    return BLASIUS_STATUS_OK;
}

} // namespace

extern "C" {

// The tier pairs. Each takes its own return address: the caller's code.

blasius_status blasius_set_provider(blasius_slot slot, const blasius_provider_spec* spec) {
    return provider(kApp, c_value(slot), spec, BLASIUS_RETURN_ADDRESS());
}
blasius_status blasius_default_provider(blasius_slot slot, const blasius_provider_spec* spec) {
    return provider(kConsumer, c_value(slot), spec, BLASIUS_RETURN_ADDRESS());
}

blasius_status blasius_set_baseline(blasius_slot slot, const blasius_provider_spec* spec) {
    return baseline(kApp, c_value(slot), spec, BLASIUS_RETURN_ADDRESS());
}
blasius_status blasius_default_baseline(blasius_slot slot, const blasius_provider_spec* spec) {
    return baseline(kConsumer, c_value(slot), spec, BLASIUS_RETURN_ADDRESS());
}

blasius_status blasius_set_auto_order(blasius_slot slot, const char* const* words, size_t n) {
    return autoOrder(kApp, c_value(slot), words, n, BLASIUS_RETURN_ADDRESS());
}
blasius_status blasius_default_auto_order(blasius_slot slot, const char* const* words, size_t n) {
    return autoOrder(kConsumer, c_value(slot), words, n, BLASIUS_RETURN_ADDRESS());
}

blasius_status blasius_set_adapter_pin_libs(const char* const* paths, size_t n) {
    return adapterPinLibs(kApp, paths, n, BLASIUS_RETURN_ADDRESS());
}
blasius_status blasius_default_adapter_pin_libs(const char* const* paths, size_t n) {
    return adapterPinLibs(kConsumer, paths, n, BLASIUS_RETURN_ADDRESS());
}

blasius_status blasius_set_threads(int n) { return threads(kApp, n, BLASIUS_RETURN_ADDRESS()); }
blasius_status blasius_default_threads(int n) { return threads(kConsumer, n, BLASIUS_RETURN_ADDRESS()); }

blasius_status blasius_set_on_missing(blasius_on_missing value) { return onMissing(kApp, c_value(value), BLASIUS_RETURN_ADDRESS()); }
blasius_status blasius_default_on_missing(blasius_on_missing value) {
    return onMissing(kConsumer, c_value(value), BLASIUS_RETURN_ADDRESS());
}

blasius_status blasius_set_sparse_on_missing(blasius_sparse_on_missing value) {
    return sparseOnMissing(kApp, c_value(value), BLASIUS_RETURN_ADDRESS());
}
blasius_status blasius_default_sparse_on_missing(blasius_sparse_on_missing value) {
    return sparseOnMissing(kConsumer, c_value(value), BLASIUS_RETURN_ADDRESS());
}

blasius_status blasius_set_fortran_unserved(blasius_fortran_unserved value) {
    return fortranUnserved(kApp, c_value(value), BLASIUS_RETURN_ADDRESS());
}
blasius_status blasius_default_fortran_unserved(blasius_fortran_unserved value) {
    return fortranUnserved(kConsumer, c_value(value), BLASIUS_RETURN_ADDRESS());
}

blasius_status blasius_set_nancheck(blasius_nancheck value) { return nancheck(kApp, c_value(value), BLASIUS_RETURN_ADDRESS()); }
blasius_status blasius_default_nancheck(blasius_nancheck value) { return nancheck(kConsumer, c_value(value), BLASIUS_RETURN_ADDRESS()); }

blasius_status blasius_set_row_major(blasius_row_major value) { return rowMajor(kApp, c_value(value), BLASIUS_RETURN_ADDRESS()); }
blasius_status blasius_default_row_major(blasius_row_major value) { return rowMajor(kConsumer, c_value(value), BLASIUS_RETURN_ADDRESS()); }

blasius_status blasius_set_load(blasius_load value) { return load(kApp, c_value(value), BLASIUS_RETURN_ADDRESS()); }
blasius_status blasius_default_load(blasius_load value) { return load(kConsumer, c_value(value), BLASIUS_RETURN_ADDRESS()); }

blasius_status blasius_set_log(const char* level) { return log(kApp, level, BLASIUS_RETURN_ADDRESS()); }
blasius_status blasius_default_log(const char* level) { return log(kConsumer, level, BLASIUS_RETURN_ADDRESS()); }

blasius_status blasius_set_preload(unsigned flags) { return preload(kApp, flags, BLASIUS_RETURN_ADDRESS()); }
blasius_status blasius_default_preload(unsigned flags) { return preload(kConsumer, flags, BLASIUS_RETURN_ADDRESS()); }

blasius_status blasius_set_log_sink(blasius_log_fn fn, void* user) {
    return logSink(blasius::SinkTier::Application, fn, user, BLASIUS_RETURN_ADDRESS());
}
blasius_status blasius_default_log_sink(blasius_log_fn fn, void* user) {
    return logSink(blasius::SinkTier::ConsumerDefault, fn, user, BLASIUS_RETURN_ADDRESS());
}

blasius_status blasius_set_config_file(const char* path) {
    const void* ra = BLASIUS_RETURN_ADDRESS();
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        if (path == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
        return toC(Configuration::instance().resolver().set_config_file(path, who));
    });
}

blasius_status blasius_set_config_text(const char* text) {
    const void* ra = BLASIUS_RETURN_ADDRESS();
    return guarded([&]() -> blasius_status {
        const auto who = requestCaller(ra);
        if (text == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
        return toC(Configuration::instance().resolver().set_config_text(text, who));
    });
}

blasius_status blasius_explain(blasius_field field, blasius_slot slot, blasius_provenance* out, void* buf, size_t cap, size_t* needed) {
    if (needed != nullptr) { *needed = 0; }
    if (out == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
    *out = blasius_provenance{};
    const auto st = guarded([&]() -> blasius_status {
        const auto f = c_value(field);
        if (f == BLASIUS_FIELD_LOG_SINK) { return writeReport(logSinkReport(), out, buf, cap, needed); }
        if (f < BLASIUS_FIELD_PROVIDER || f > BLASIUS_FIELD_FORTRAN_UNSERVED) { return BLASIUS_STATUS_BAD_VALUE; }
        const auto cf = static_cast<cfg::field>(f);
        cfg::slot s = cfg::slot::dense_lp64;
        if (f <= BLASIUS_FIELD_AUTO_ORDER && (!toSlot(c_value(slot), s) || cfg::is_all(s))) { return BLASIUS_STATUS_BAD_VALUE; }
        const auto report = Configuration::instance().resolver().report(cf, cfg::surface_of(s), cfg::width_of(s));
        return writeReport(report, out, buf, cap, needed);
    });
    if (st != BLASIUS_STATUS_OK) { *out = blasius_provenance{}; }
    return st;
}

} // extern "C"
