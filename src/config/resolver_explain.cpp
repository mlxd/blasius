// SPDX-License-Identifier: Apache-2.0
/**
 * @file resolver_explain.cpp
 * @brief The resolver's answers: typed snapshots with provenance, and their text.
 */
#include <charconv>

#include "provider_config.hpp"
#include "resolver_impl.hpp"

namespace blasius::config {

using detail::merge_field;

namespace {

presets::Width preset_width(width w) { return w == width::ilp64 ? presets::Width::Ilp64 : presets::Width::Lp64; }

/**
 * @brief Fill a word's preset into `stated`: mangling, lapacke and omp.
 *
 * Explicit fields stay as stated. The Shipped baseline's omp is the family this build linked
 * (openmpFamily()), not the preset's.
 */
owned_spec fill_preset(const owned_spec& stated, surface s, width w, std::optional<presets::Platform> platform,
                       std::optional<presets::Provider>& preset_out) {
    owned_spec eff = stated;
    preset_out.reset();
    if (!stated.name) { return eff; }
    for (const auto& info : presets::kProviders) {
        if (info.word == *stated.name) {
            preset_out = info.provider;
            break;
        }
    }
    if (!preset_out || s != surface::dense || !platform) { return eff; }

    const auto kind = stated.binding == binding::static_link ? presets::ArtifactKind::Static : presets::ArtifactKind::Shared;
    const auto other = kind == presets::ArtifactKind::Static ? presets::ArtifactKind::Shared : presets::ArtifactKind::Static;
    const presets::Artifact* art = presets::find_artifact(*preset_out, *platform, preset_width(w), kind);
    if (art == nullptr) { art = presets::find_artifact(*preset_out, *platform, preset_width(w), other); }
    if (art != nullptr) {
        const auto fill = [](std::optional<std::string>& dst, std::string_view v) {
            if (!dst && !v.empty()) { dst = std::string(v); }
        };
        fill(eff.prefix, art->mangling.c_prefix);
        fill(eff.suffix, art->mangling.c_suffix);
        fill(eff.fortran_prefix, art->mangling.f_prefix);
        fill(eff.fortran_suffix, art->mangling.f_suffix);
    }
    if (const presets::ProviderFacts* f = presets::find_facts(*preset_out, *platform)) {
        if (eff.lapacke == lapacke{}) {
            switch (f->lapacke) {
                case presets::Lapacke::Native: eff.lapacke = lapacke::native; break;
                case presets::Lapacke::Adapter: eff.lapacke = lapacke::adapter; break;
                case presets::Lapacke::Auto: eff.lapacke = lapacke::auto_; break;
            }
        }
        if (eff.cblas == cblas{}) {
            switch (f->cblas) {
                case presets::Cblas::Native: eff.cblas = cblas::native; break;
                case presets::Cblas::Adapter: eff.cblas = cblas::adapter; break;
                case presets::Cblas::Auto: eff.cblas = cblas::auto_; break;
            }
        }
        if (eff.fortran_returns == fortran_returns{}) {
            switch (f->fortran_returns) {
                case presets::FortranReturns::Gnu: eff.fortran_returns = fortran_returns::gnu; break;
                case presets::FortranReturns::Intel: eff.fortran_returns = fortran_returns::intel; break;
                case presets::FortranReturns::F2c: eff.fortran_returns = fortran_returns::f2c; break;
            }
        }
        if (eff.omp == omp{}) {
            switch (openmpFamily(*f)) {
                case presets::OpenMpFamily::None: eff.omp = omp::none; break;
                case presets::OpenMpFamily::Gnu: eff.omp = omp::gnu; break;
                case presets::OpenMpFamily::Llvm: eff.omp = omp::llvm; break;
                case presets::OpenMpFamily::Intel: eff.omp = omp::intel; break;
            }
        }
    }
    return eff;
}

void log_lost(const std::string& key, const std::vector<shadowed_request>& shadowed, std::vector<detail::message>& out,
              blasius_slot slot = BLASIUS_SLOT_NONE) {
    for (const auto& s : shadowed) {
        if (s.why != shadowed_request::reason::lower_tier) { continue; }
        std::string who = s.caller.empty() ? std::string{} : " from " + s.caller.describe();
        out.push_back({
            .lv = log_level::info,
            // NOLINTNEXTLINE(performance-inefficient-string-concatenation): one message, built once per explained field
            .text = key + ": " + to_string(s.src) + who + " wanted '" + s.value + "'; " + s.detail,
            .event = BLASIUS_LOG_EVENT_CONFIG_SHADOWED,
            .slot = slot,
        });
    }
}

/** @brief The blasius_slot of one Slot, for log records. */
blasius_slot c_slot(surface s, width w) { return static_cast<blasius_slot>(static_cast<int>(make_slot(s, w))); }

/** @brief Provenance from a merge: the winner, or the fallback source when nothing was stated. */
provenance make_prov(const detail::merge_result& m, source fallback) {
    provenance p;
    p.shadowed = m.shadowed;
    if (m.win != nullptr) {
        p.src = m.win->src;
        p.caller = m.win->caller;
        p.origin = m.win->origin;
    } else {
        p.src = fallback;
    }
    return p;
}

} // namespace

const char* resolver::env(const char* name) const {
    // opt is fixed at construction: no lock needed.
    return st_->opt.getenv_fn(name);
}

expected<provider_choice, status> resolver::preview(field f, slot s, width w, const provider_spec& spec) const {
    if (f != field::provider && f != field::baseline) { return unexpected(status::bad_value); }
    const detail::level lv = is_all(s) ? detail::level::all : detail::level::specific;
    // opt is fixed at construction: no lock needed.
    const auto canon = detail::check_spec(spec, f == field::baseline, lv, st_->opt.lib_key_ok);
    if (!canon) { return unexpected(canon.error().code); }
    provider_choice out;
    out.from_default_search = false;
    out.stated = owned_spec::parse(*canon).value_or(owned_spec{});
    out.effective = fill_preset(out.stated, surface_of(s), w, st_->opt.platform, out.preset);
    out.is_auto = out.stated.name && *out.stated.name == "auto";
    out.width_stated = lv == detail::level::specific;
    out.prov.src = source::application;
    return out;
}

slot_config resolver::state::build_slot(surface s, width w, bool log_shadowed, std::vector<detail::message>& out) const {
    const detail::scope sc = slot_scope(s, w);
    slot_config c;
    c.surf = s;
    c.wid = w;
    c.resolved = sc.frozen;

    const auto choice = [&](field f, provider_choice& pc) {
        const auto m = merge_field(reqs, f, sc);
        pc.prov = make_prov(m, source::default_search);
        pc.from_default_search = m.win == nullptr;
        pc.width_stated = m.win != nullptr && m.win->lv == detail::level::specific;
        if (m.win != nullptr) {
            pc.stated = owned_spec::parse(m.win->text).value_or(owned_spec{});
        } else if (f == field::baseline) {
            // The Baseline provider that serves when none is configured: sparse has one built in.
            pc.stated.name = s == surface::sparse ? "reference" : "shipped-baseline";
        }
        pc.effective = fill_preset(pc.stated, s, w, opt.platform, pc.preset);
        pc.is_auto = pc.stated.name && *pc.stated.name == "auto";
        if (log_shadowed) { log_lost(detail::key_name(f, s, detail::level::specific, w), pc.prov.shadowed, out, c_slot(s, w)); }
    };
    choice(field::provider, c.provider);
    choice(field::baseline, c.baseline);

    const auto m = merge_field(reqs, field::auto_order, sc);
    c.auto_order_prov = make_prov(m, source::auto_);
    if (m.win != nullptr) {
        c.auto_order = detail::split_commas(m.win->text);
    } else {
        for (const auto w2 : default_auto_order(s, opt.platform, opt.vendor, opt.build_auto_order)) {
            c.auto_order.emplace_back(w2);
        }
    }
    if (log_shadowed) {
        log_lost(detail::key_name(field::auto_order, s, detail::level::specific, w), c.auto_order_prov.shadowed, out, c_slot(s, w));
    }
    return c;
}

process_config resolver::state::build_process(bool log_shadowed, std::vector<detail::message>& out) const {
    const detail::scope sc = process_scope();
    process_config c;
    c.resolved = proc_frozen;

    const auto get = [&](field f, auto&& assign, auto& slot_out) {
        const auto m = merge_field(reqs, f, sc);
        slot_out.prov = make_prov(m, source::default_search);
        if (m.win != nullptr) { assign(slot_out.value, m.win->text); }
        if (log_shadowed) { log_lost(to_string(f), slot_out.prov.shadowed, out); }
    };
    get(
        field::threads,
        [](auto& v, const std::string& t) {
            std::int64_t n = 0;
            std::from_chars(t.data(), t.data() + t.size(), n);
            v = n;
        },
        c.threads);
    get(
        field::on_missing, [](auto& v, const std::string& t) { v = t == "abort" ? on_missing::abort : on_missing::baseline; },
        c.on_missing);
    get(
        field::sparse_on_missing,
        [](auto& v, const std::string& t) {
            for (const auto m : {sparse_on_missing::baseline, sparse_on_missing::abort, sparse_on_missing::status}) {
                if (t == to_string(m)) { v = m; }
            }
        },
        c.sparse_on_missing);
    get(
        field::fortran_unserved, [](auto& v, const std::string& t) { v = t == "abort" ? fortran_unserved::abort : fortran_unserved::info; },
        c.fortran_unserved);
    get(field::nancheck, [](auto& v, const std::string& t) { v = t == "on" ? nancheck::on : nancheck::off; }, c.nancheck);
    get(field::row_major, [](auto& v, const std::string& t) { v = t == "fast" ? row_major::fast : row_major::exact; }, c.row_major);
    get(field::load, [](auto& v, const std::string& t) { v = t == "eager" ? load_mode::eager : load_mode::lazy; }, c.load);
    get(field::log, [](auto& v, const std::string& t) { v = t; }, c.log);
    get(
        field::preload,
        [](auto& v, const std::string& t) {
            v = 0;
            for (const auto& w : detail::split_commas(t)) {
                if (w == "named") { v |= preload_named; }
                if (w == "global") { v |= preload_global; }
            }
        },
        c.preload);
    get(field::adapter_pin_libs, [](auto& v, const std::string& t) { v = detail::split_commas(t); }, c.adapter_pin_libs);
    get(field::default_width, [](auto& v, const std::string& t) { v = t == "ilp64" ? width::ilp64 : width::lp64; }, c.default_width);
    return c;
}

namespace detail {

std::string slot_field_text(const slot_config& c, field f) {
    const auto choice_text = [](const provider_choice& pc) {
        return pc.from_default_search && !pc.stated.has_identity() ? std::string("(default search)") : pc.stated.to_string();
    };
    switch (f) {
        case field::provider: return choice_text(c.provider);
        case field::baseline: return choice_text(c.baseline);
        case field::auto_order: {
            std::string t;
            for (std::size_t i = 0; i < c.auto_order.size(); ++i) {
                t += (i == 0 ? "" : ",") + c.auto_order[i];
            }
            return t;
        }
        default: return {};
    }
}

std::string process_field_text(const process_config& c, field f) {
    switch (f) {
        case field::threads: return c.threads.value ? std::to_string(*c.threads.value) : "(unset)";
        case field::on_missing: return c.on_missing.value == on_missing::abort ? "abort" : "baseline";
        case field::sparse_on_missing: return c.sparse_on_missing.value ? to_string(*c.sparse_on_missing.value) : "(unset)";
        case field::fortran_unserved: return to_string(c.fortran_unserved.value);
        // NOLINTNEXTLINE(readability-avoid-nested-conditional-operator): one condition per arm, read as a table
        case field::nancheck: return c.nancheck.value ? (*c.nancheck.value == nancheck::on ? "on" : "off") : "(unset)";
        case field::row_major: return c.row_major.value == row_major::fast ? "fast" : "exact";
        case field::load: return c.load.value == load_mode::eager ? "eager" : "lazy";
        case field::log: return c.log.value ? *c.log.value : "(unset)";
        case field::preload: {
            std::string t;
            if ((c.preload.value & preload_named) != 0) { t += "named"; }
            if ((c.preload.value & preload_global) != 0) { t += t.empty() ? "global" : ",global"; }
            return t.empty() ? "none" : t;
        }
        case field::default_width: return to_string(c.default_width.value);
        case field::adapter_pin_libs: {
            std::string t;
            for (const auto& path : c.adapter_pin_libs.value) {
                t += (t.empty() ? "" : ",") + path;
            }
            return t.empty() ? "(none)" : t;
        }
        default: return {};
    }
}

namespace {

/** @brief Append provenance as text. */
void write_prov(std::string& o, const provenance& p) {
    o += "    source: ";
    o += to_string(p.src);
    if (!p.origin.empty()) { o += " at " + p.origin; }
    if (!p.caller.empty()) { o += " from " + p.caller.describe(); }
    o += '\n';
    for (const auto& s : p.shadowed) {
        o += "    shadowed: ";
        o += to_string(s.src);
        o += " '" + s.value + "'";
        if (!s.caller.empty()) { o += " from " + s.caller.describe(); }
        if (!s.origin.empty()) { o += " at " + s.origin; }
        o += ": ";
        o += to_string(s.why);
        if (!s.detail.empty()) { o += " (" + s.detail + ")"; }
        o += '\n';
    }
}

/** @brief Append a provider choice and its provenance as text. */
void write_choice(std::string& o, const char* name, const provider_choice& pc, const slot_config& c) {
    o += "  ";
    o += name;
    o += " = " + slot_field_text(c, std::string_view{name} == "provider" ? field::provider : field::baseline) + '\n';
    write_prov(o, pc.prov);
    if (pc.stated.has_identity()) {
        const std::string eff = pc.effective.to_string();
        if (eff != pc.stated.to_string()) { o += "    effective: " + eff + '\n'; }
    }
}

} // namespace
} // namespace detail

field_report resolver::report(field f, surface s, width w) {
    field_report r;
    std::vector<detail::message> out;
    {
        const std::scoped_lock lk(st_->mu);
        st_->load_locked(out);
        if (detail::is_slot_field(f)) {
            const slot_config c = st_->build_slot(s, w, false, out);
            r.value = detail::slot_field_text(c, f);
            // NOLINTNEXTLINE(readability-avoid-nested-conditional-operator): one condition per arm, read as a table
            r.prov = f == field::provider ? c.provider.prov : f == field::baseline ? c.baseline.prov : c.auto_order_prov;
        } else {
            const process_config c = st_->build_process(false, out);
            r.value = detail::process_field_text(c, f);
            switch (f) {
                case field::threads: r.prov = c.threads.prov; break;
                case field::on_missing: r.prov = c.on_missing.prov; break;
                case field::sparse_on_missing: r.prov = c.sparse_on_missing.prov; break;
                case field::fortran_unserved: r.prov = c.fortran_unserved.prov; break;
                case field::nancheck: r.prov = c.nancheck.prov; break;
                case field::row_major: r.prov = c.row_major.prov; break;
                case field::load: r.prov = c.load.prov; break;
                case field::log: r.prov = c.log.prov; break;
                case field::preload: r.prov = c.preload.prov; break;
                case field::default_width: r.prov = c.default_width.prov; break;
                case field::adapter_pin_libs: r.prov = c.adapter_pin_libs.prov; break;
                default: break;
            }
        }
    }
    for (const auto& m : out) {
        try {
            st_->opt.sink(m);
        } catch (...) { // NOLINT(bugprone-empty-catch): a sink must not take the caller down
        }
    }
    return r;
}

std::string resolver::explain() {
    std::string o;
    std::vector<detail::message> out;
    {
        const std::scoped_lock lk(st_->mu);
        st_->load_locked(out);
        const process_config pc = st_->build_process(false, out);
        o += std::string("process-wide") + (pc.resolved ? " [resolved]\n" : " [not resolved]\n");
        const auto line = [&](field f, const provenance& p) {
            o += std::string("  ") + to_string(f) + " = " + detail::process_field_text(pc, f) + '\n';
            detail::write_prov(o, p);
        };
        line(field::default_width, pc.default_width.prov);
        line(field::threads, pc.threads.prov);
        line(field::on_missing, pc.on_missing.prov);
        line(field::sparse_on_missing, pc.sparse_on_missing.prov);
        line(field::fortran_unserved, pc.fortran_unserved.prov);
        line(field::nancheck, pc.nancheck.prov);
        line(field::row_major, pc.row_major.prov);
        line(field::load, pc.load.prov);
        line(field::log, pc.log.prov);
        line(field::preload, pc.preload.prov);
        line(field::adapter_pin_libs, pc.adapter_pin_libs.prov);
        for (const surface s : {surface::dense, surface::sparse}) {
            for (const width w : {width::lp64, width::ilp64}) {
                const slot_config c = st_->build_slot(s, w, false, out);
                o += std::string(to_string(s)) + '.' + to_string(w) + (c.resolved ? " [resolved]\n" : " [not resolved]\n");
                detail::write_choice(o, "provider", c.provider, c);
                detail::write_choice(o, "baseline", c.baseline, c);
                const std::string order = detail::slot_field_text(c, field::auto_order);
                o += "  auto_order = " + (order.empty() ? std::string("(empty)") : order) + '\n';
                detail::write_prov(o, c.auto_order_prov);
            }
        }
        if (!st_->notes.empty()) {
            o += "notes\n";
            for (const auto& n : st_->notes) {
                o += "  " + n + '\n';
            }
        }
    }
    for (const auto& m : out) {
        try {
            st_->opt.sink(m);
        } catch (...) { // NOLINT(bugprone-empty-catch): a sink must not take the caller down
        }
    }
    return o;
}

} // namespace blasius::config
