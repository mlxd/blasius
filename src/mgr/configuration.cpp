// SPDX-License-Identifier: Apache-2.0
/**
 * @file configuration.cpp
 * @brief Configuration requests wired to dispatch (configuration.hpp): each
 *        request is recorded by the resolver, then applied to the dense and
 *        sparse Slots it reaches.
 *
 * Before a Slot resolves, a request only changes what its first use will
 * choose. After, an Application override of `provider` is a Swap, and the
 * process-wide fields that can change live are pushed to the dispatch table
 * at once (ADR 0004).
 */
#include "configuration.hpp"

#include <algorithm>
#include <limits>
#include <vector>

#include "logging.hpp"
#include "preload_source.hpp"
#include "registry.hpp"

namespace blasius {

namespace {

namespace cfg = blasius::config;

constexpr cfg::IndexWidth indexWidth(cfg::width w) { return w == cfg::width::ilp64 ? cfg::IndexWidth::ILP64 : cfg::IndexWidth::LP64; }

std::vector<cfg::width> widthsOf(cfg::slot s) {
    if (cfg::is_all(s)) { return {cfg::width::lp64, cfg::width::ilp64}; }
    return {cfg::width_of(s)};
}

/** @brief A private table's first-use hook: the eager load of its Configuration. */
void firstUseHook(void* context) { static_cast<Configuration*>(context)->firstUse(); }

/**
 * @brief The status of an `all` request after one more width's Swap: a failure, or
 *        SwappedWithBypass when either width published with a Bypass.
 */
constexpr Status combineSwaps(Status so_far, Status next) { return ok(next) && so_far == Status::SwappedWithBypass ? so_far : next; }

} // namespace

namespace detail {

void processFirstUse(void* /*context*/) { Configuration::instance().firstUse(); }

void lapackeSetNancheck(int flag, const void* return_address) {
    (void)Configuration::instance().nancheck(cfg::tier::application, flag != 0 ? cfg::nancheck::on : cfg::nancheck::off,
                                             cfg::caller_from_address(return_address));
}

int lapackeGetNancheck() { return Configuration::instance().nancheckEffective() ? 1 : 0; }

} // namespace detail

Configuration::Configuration(cfg::resolver& resolver, DispatchTable& dense, sparse::SparseSlots& sparse) :
    resolver_(resolver), dense_(dense), sparse_(sparse) {
    dense_.setFirstUseHook(&firstUseHook, this);
    sparse_.setFirstUseHook(&firstUseHook, this);
}

Configuration& Configuration::instance() {
    // Leaked, like the tables it drives.
    static auto* c = new Configuration(cfg::process_resolver(), DispatchTable::instance(), sparse::SparseSlots::instance());
    return *c;
}

void Configuration::firstUse() {
    bool expected = false;
    // Once. A call that re-enters from the eager load (or arrives while it
    // runs on another thread) goes on lazily.
    if (!started_.compare_exchange_strong(expected, true)) { return; }
    dense_.ensureFirstUse(); // the process-wide fields, frozen here
    if (resolver_.process_view().load.value == cfg::load_mode::eager) { eagerLoad(); }
}

std::vector<cfg::slot> Configuration::configuredSlots() {
    std::vector<cfg::slot> slots;
    for (const auto surf : {cfg::surface::dense, cfg::surface::sparse}) {
        for (const auto w : {cfg::width::lp64, cfg::width::ilp64}) {
            const auto sc = resolver_.view(surf, w);
            if (sc.provider.from_default_search && sc.baseline.from_default_search) { continue; }
            slots.push_back(cfg::make_slot(surf, w));
        }
    }
    return slots;
}

namespace {

/**
 * @brief Whether the dense provider `info` describes is one `choice` names: one of the candidates
 *        `dense` would try, or, for the `preload` source, a preload.
 */
bool denseServes(const DispatchTable& dense, const cfg::provider_choice& choice, cfg::IndexWidth width, const SlotInfo& info) {
    if (detail::selectsPreload(choice)) { return info.binding_mode == BindingMode::Preload; }
    const auto& path = info.library_path;
    if (path.empty()) { return false; }
    const auto candidates = dense.candidates(choice, width);
    return std::ranges::any_of(candidates, [&](const cfg::ProviderConfig& c) { return c.lib_path == path; });
}

/** @brief Whether sparse `entry` is the provider `choice` names. */
bool sparseServes(const cfg::provider_choice& choice, const sparse::ProviderEntry& entry) {
    const auto& st = choice.stated;
    if (st.name) { return entry.name == *st.name; }
    if (st.path) { return entry.library_path == *st.path; }
    if (st.lib) { return entry.library_path == *st.lib; }
    return false;
}

/**
 * @brief Whether the Slot's provider must be the one `choice` names: a stated provider.
 *
 * The Default search and `auto` (the Best-available search, which may end at the Baseline provider)
 * are whatever the Slot got.
 */
bool stated(const cfg::provider_choice& choice) { return !choice.from_default_search && !choice.is_auto; }

} // namespace

std::vector<SlotLoad> Configuration::load(const std::vector<cfg::slot>& slots) {
    std::vector<SlotLoad> out;
    out.reserve(slots.size());
    for (const auto s : slots) {
        const auto surf = cfg::surface_of(s);
        const auto w = cfg::width_of(s);
        const auto iw = indexWidth(w);
        SlotLoad r{.slot = s, .status = Status::Ok};
        // Whether the configured providers are the ones that ended up open is
        // judged only where this call chose them: a Slot resolved earlier (or
        // a Baseline provider opened earlier) is as its first use left it, and
        // a Swap or a `baseline` override racing this call would otherwise
        // look like a fallback.
        const bool resolving = !resolver_.is_resolved(surf, w);
        if (surf == cfg::surface::sparse) {
            const auto* active = sparse_.active(iw);
            if (active == nullptr) { // on_missing or sparse.on_missing refused the fallback
                r.status = Status::NoProvider;
                out.push_back(r);
                continue;
            }
            const auto& baseline = sparse_.baseline(iw);
            const auto sc = resolver_.view(surf, w); // resolved by now
            if (resolving &&
                ((stated(sc.provider) && !sparseServes(sc.provider, *active)) ||
                 (stated(sc.baseline) && !sparseServes(sc.baseline, baseline)))) {
                r.status = Status::LibraryNotFound;
            }
            out.push_back(r);
            continue;
        }

        const bool opening = dense_.baselinePath(iw).empty();
        (void)dense_.ensureProvider(iw); // falls back, with a Warning, as the lazy path would
        const auto info = dense_.slotInfo(iw);
        const auto sc = resolver_.view(surf, w);
        // The configured provider's own failure, where the Slot recorded one.
        const auto failure = [&](Status otherwise) { return ok(info.last_failure_status) ? otherwise : info.last_failure_status; };
        if (!info.active) {
            r.status = stated(sc.provider) ? failure(Status::NoProvider) : Status::NoProvider;
        } else if (resolving && stated(sc.provider) && !denseServes(dense_, sc.provider, iw, info)) {
            r.status = failure(Status::LibraryNotFound);
        } else if (!dense_.openBaseline(iw) ||
                   (opening && stated(sc.baseline) &&
                    !denseServes(dense_, sc.baseline, iw, SlotInfo{.library_path = dense_.baselinePath(iw)}))) {
            r.status = Status::LibraryNotFound;
        }
        out.push_back(r);
    }
    return out;
}

void Configuration::eagerLoad() {
    for (const auto& r : load(configuredSlots())) {
        const auto name = std::string{cfg::to_string(cfg::surface_of(r.slot))} + "." + cfg::to_string(cfg::width_of(r.slot));
        const auto slot = static_cast<blasius_slot>(static_cast<int>(r.slot));
        if (ok(r.status)) {
            blasius::log(LogLevel::Info, {.event = BLASIUS_LOG_EVENT_PROVIDER_OPENED, .slot = slot},
                         "load = eager: opened the providers of ", name);
        } else {
            // The lazy path has logged what fell back to what.
            blasius::log(LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE, .slot = slot}, "load = eager: ", name,
                         " did not open as configured (", to_string(r.status), ")");
        }
    }
}

ProviderRequestResult Configuration::provider(cfg::tier t, cfg::slot s, const provider_spec& spec, const cfg::caller_info& who) {
    const auto surf = cfg::surface_of(s);
    const auto swapOne = [&](cfg::width w, const cfg::provider_choice& choice) {
        // `auto` is a Swap to the best available provider (dense), or to the
        // reference provider (sparse, which takes no part in auto).
        return surf == cfg::surface::dense ? toStatus(dense_.swapTo(indexWidth(w), choice, who))
                                           : toStatus(sparse_.swapTo(indexWidth(w), choice, who));
    };

    ProviderRequestResult r;
    if (t == cfg::tier::application) {
        std::vector<cfg::width> resolved;
        for (const auto w : widthsOf(s)) {
            if (resolver_.is_resolved(surf, w)) { resolved.push_back(w); }
        }
        if (!resolved.empty()) {
            // After resolution an Application override of the provider is a
            // Swap. Swap first; record only what published.
            std::vector<cfg::width> swapped;
            for (const auto w : resolved) {
                const auto choice = resolver_.preview(cfg::field::provider, s, w, spec);
                if (!choice) {
                    r.code = choice.error();
                    return r;
                }
                r.swap_attempted = true;
                r.swap = combineSwaps(r.swap, swapOne(w, *choice));
                if (!ok(r.swap)) {
                    // Keep what did publish (one width of an `all` request) truthful.
                    for (const auto done : swapped) {
                        (void)resolver_.provider(t, cfg::make_slot(surf, done), spec, who);
                    }
                    return r;
                }
                swapped.push_back(w);
            }
            r.code = resolver_.provider(t, s, spec, who).code;
            return r;
        }
    }

    const auto out = resolver_.provider(t, s, spec, who);
    r.code = out.code;
    if (t == cfg::tier::application && out.code == status::ok && out.post_resolution) {
        // The Slot resolved between the check above and the record: Swap to
        // what it now resolves to.
        for (const auto w : widthsOf(s)) {
            if (!resolver_.is_resolved(surf, w)) { continue; }
            r.swap_attempted = true;
            r.swap = combineSwaps(r.swap, swapOne(w, resolver_.view(surf, w).provider));
            if (!ok(r.swap)) { break; }
        }
    }
    return r;
}

cfg::outcome Configuration::baseline(cfg::tier t, cfg::slot s, const provider_spec& spec, const cfg::caller_info& who) {
    auto out = resolver_.baseline(t, s, spec, who);
    if (t == cfg::tier::application && out.code == status::ok && out.post_resolution && cfg::surface_of(s) == cfg::surface::dense) {
        // From then on: the next Gap hit opens the new Baseline provider.
        dense_.retireBaseline();
    }
    return out;
}

cfg::outcome Configuration::onMissing(cfg::tier t, cfg::on_missing v, const cfg::caller_info& who) {
    auto out = resolver_.on_missing(t, v, who);
    if (t == cfg::tier::application && out.code == status::ok && out.post_resolution) {
        dense_.applyOnMissing(v == cfg::on_missing::abort ? OnMissing::Abort : OnMissing::Baseline);
        sparse_.refreshOnMissing(); // sparse follows it, unless sparse.on_missing is set
    }
    return out;
}

cfg::outcome Configuration::sparseOnMissing(cfg::tier t, cfg::sparse_on_missing v, const cfg::caller_info& who) {
    auto out = resolver_.sparse_on_missing(t, v, who);
    if (t == cfg::tier::application && out.code == status::ok && out.post_resolution) { sparse_.refreshOnMissing(); }
    return out;
}

cfg::outcome Configuration::fortranUnserved(cfg::tier t, cfg::fortran_unserved v, const cfg::caller_info& who) {
    auto out = resolver_.fortran_unserved(t, v, who);
    if (t == cfg::tier::application && out.code == status::ok && out.post_resolution) { dense_.applyFortranUnserved(v); }
    return out;
}

cfg::outcome Configuration::threads(cfg::tier t, std::int64_t n, const cfg::caller_info& who) {
    auto out = resolver_.threads(t, n, who);
    if (t == cfg::tier::application && out.code == status::ok && out.post_resolution && n >= 0 && n <= std::numeric_limits<int>::max()) {
        (void)dense_.applyNumThreads(static_cast<int>(n));
        // One count covers every Slot, sparse included.
        if (const auto count = dense_.requestedThreads()) { sparse_.applyNumThreads(*count); }
    }
    return out;
}

cfg::outcome Configuration::log(cfg::tier t, std::string_view v, const cfg::caller_info& who) {
    auto out = resolver_.log(t, v, who);
    if (t == cfg::tier::application && out.code == status::ok && out.post_resolution) {
        if (const auto level = parseLogLevel(v)) { setLogLevel(*level); }
    }
    return out;
}

cfg::outcome Configuration::nancheck(cfg::tier t, cfg::nancheck v, const cfg::caller_info& who) {
    auto out = resolver_.nancheck(t, v, who);
    // Before first use, first use applies the same value again: an
    // Application override outranks every other source.
    if (t == cfg::tier::application && out.code == status::ok) { dense_.applyNancheck(v == cfg::nancheck::on); }
    return out;
}

cfg::outcome Configuration::preload(cfg::tier t, unsigned flags, const cfg::caller_info& who) {
    auto out = resolver_.preload(t, flags, who);
    if (t == cfg::tier::application && out.code == status::ok && out.post_resolution) {
        if (const auto missing = detail::uncompiledPreloadNote(flags); !missing.empty()) {
            blasius::log(LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_CONFIG_IGNORED}, missing, " (application",
                         who.empty() ? std::string{} : " (" + who.describe() + ")", "); it is not used");
        }
    }
    return out;
}

bool Configuration::nancheckEffective() {
    if (const auto v = resolver_.process_view().nancheck.value) { return *v == cfg::nancheck::on; }
    return detail::adapterNancheck();
}

cfg::outcome Configuration::load(cfg::tier t, cfg::load_mode v, const cfg::caller_info& who) {
    auto out = resolver_.load(t, v, who);
    if (t == cfg::tier::application && out.code == status::ok && out.post_resolution && v == cfg::load_mode::eager) { eagerLoad(); }
    return out;
}

} // namespace blasius
