// SPDX-License-Identifier: Apache-2.0
/**
 * @file dispatch_table.cpp
 * @brief The dense dispatch table (dispatch_table.hpp): provider preparation,
 *        Swap, first-use resolution, Gap filling and introspection.
 *
 * Read dispatch_table.hpp first: it explains the immutable per-width symbol
 * tables, the prepare-then-publish Swap (ADR 0009) and how a Gap is filled
 * from the Baseline provider (ADR 0008). This file holds the slow paths; the
 * hot path is the stub in stub_dispatch.hpp.
 */
#include "dispatch_table.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <system_error>

#include "blasius/blasius_export.h"
#include "library_registry.hpp"
#include "logging.hpp"
#include "missing_routine.hpp"
#include "preload_source.hpp"
#include "provider_isolation.hpp"
#include "registry.hpp"
#include "static_registry.hpp"
#include "unserved_stubs.hpp"
#ifdef __linux__
#include <dlfcn.h>
#include <link.h>
#endif

// The NaN-check pair BLASius serves itself (lapacke_stubs.cpp).
extern "C" {
BLASIUS_API void blasius_LAPACKE_set_nancheck(int flag);
BLASIUS_API int blasius_LAPACKE_get_nancheck(void);
BLASIUS_API void blasius_LAPACKE_set_nancheck_64(int flag);
BLASIUS_API int blasius_LAPACKE_get_nancheck_64(void);
}

namespace blasius {

namespace {

using detail::DenseRoutine;
using detail::FortranRoutine;
using detail::onCblasSurface;
using detail::PrepareContext;
using detail::SymbolTable;

const char* widthName(config::IndexWidth width) { return width == config::IndexWidth::ILP64 ? "ilp64" : "lp64"; }

/**
 * @brief The settings that choose the provider of one dense width, for messages. The width-less
 *        BLASIUS_DENSE_PROVIDER is not named: it sets the default width only.
 */
std::string_view providerSettings(config::IndexWidth width) {
    return width == config::IndexWidth::ILP64 ? "BLASIUS_DENSE_ILP64_PROVIDER (or dense.ilp64.provider in blasius.toml)"
                                              : "BLASIUS_DENSE_LP64_PROVIDER (or dense.lp64.provider in blasius.toml)";
}

/** @brief The fields of a dense record about `width`'s Slot. */
LogFields about(blasius_log_event event, config::IndexWidth width, std::string_view provider = {}, std::string_view baseline = {},
                std::string_view routine = {}) {
    return {
        .event = event,
        .slot = denseSlot(width == config::IndexWidth::ILP64),
        .routine = routine,
        .provider = provider,
        .baseline = baseline,
    };
}

/**
 * @brief " (mkl, found through vendor env var $MKLROOT/lib)" for a provider word's library, as a
 *        Swap logs it; on Linux a leaf name also says which file the loader's search opened.
 *
 * Empty for a path, a `lib=` leaf or a registration.
 */
std::string discoveredText(const SymbolTable& t) {
    if (t.cfg.discovered.empty()) { return {}; }
    std::string text = " (" + (t.cfg.provider.empty() ? std::string{} : t.cfg.provider + ", ") + "found through " + t.cfg.discovered;
    if (t.cfg.lib_path.find('/') == std::string::npos) {
        if (const char* loaded = detail::dl::loaded_path(t.loader.handle()); loaded != nullptr) {
            text += std::string{", loaded from "} + loaded;
        }
    }
    return text + ")";
}

std::atomic<std::uint64_t> g_symbol_lookups{0};
std::atomic<std::uint64_t> g_library_opens{0};

/**
 * @brief Where a resolved provider choice came from, for messages: "env BLASIUS_DENSE_PROVIDER",
 *        "file /etc/blasius.toml:3", "application (caller)".
 */
std::string describeSource(const config::provenance& p) {
    std::string s = config::to_string(p.src);
    if (!p.origin.empty()) { s += " " + p.origin; }
    if (!p.caller.empty()) { s += " (" + p.caller.describe() + ")"; }
    return s;
}

/** @brief The provider spec a programmatic Swap to `cfg` stands for, as the resolver records it. */
config::owned_spec specOf(const config::ProviderConfig& cfg) {
    config::owned_spec s;
    if (cfg.lib_path.find('/') != std::string::npos) {
        s.path = cfg.lib_path;
    } else {
        s.lib = cfg.lib_path;
    }
    if (!cfg.prefix.empty()) { s.prefix = cfg.prefix; }
    if (!cfg.suffix.empty()) { s.suffix = cfg.suffix; }
    if (cfg.fortran) {
        s.fortran_prefix = cfg.fortran->prefix;
        s.fortran_suffix = cfg.fortran->suffix;
    }
    // `auto` is what an unstated `lapacke` means, so only the others are stated.
    if (cfg.lapacke == config::LapackeSource::Native) { s.lapacke = blasius::lapacke::native; }
    if (cfg.lapacke == config::LapackeSource::Adapter) { s.lapacke = blasius::lapacke::adapter; }
    if (cfg.cblas == config::CblasSource::Native) { s.cblas = blasius::cblas::native; }
    if (cfg.cblas == config::CblasSource::Adapter) { s.cblas = blasius::cblas::adapter; }
    // Likewise `gnu` for an unstated `fortran_returns`.
    if (cfg.fortran_returns == config::FortranReturns::Intel) { s.fortran_returns = blasius::fortran_returns::intel; }
    if (cfg.fortran_returns == config::FortranReturns::F2c) { s.fortran_returns = blasius::fortran_returns::f2c; }
    return s;
}

/** @brief The `lapacke` field's word for a LAPACKE source, for logs. */
const char* lapackeName(config::LapackeSource source) {
    switch (source) {
        case config::LapackeSource::Native: return "native";
        case config::LapackeSource::Adapter: return "adapter";
        case config::LapackeSource::Auto: break;
    }
    return "auto";
}

/** @brief The `cblas` field's word for a CBLAS source, for logs. */
const char* cblasName(config::CblasSource source) {
    switch (source) {
        case config::CblasSource::Native: return "native";
        case config::CblasSource::Adapter: return "adapter";
        case config::CblasSource::Auto: break;
    }
    return "auto";
}

/**
 * @brief Whether the provider's own symbols may serve `routine`: unless its Surface's field
 *        (`cblas`, or `lapacke`) is `adapter`, which forces the Adapter.
 */
bool nativeAllowed(const SymbolTable& t, DenseRoutine routine) {
    return onCblasSurface(routine) ? t.cfg.cblas != config::CblasSource::Adapter : t.cfg.lapacke != config::LapackeSource::Adapter;
}

/** @brief Whether the Adapter of `routine`'s Surface may serve it: unless that Surface's field is `native`. */
bool adapterAllowed(const SymbolTable& t, DenseRoutine routine) {
    return onCblasSurface(routine) ? t.cfg.cblas != config::CblasSource::Native : t.cfg.lapacke != config::LapackeSource::Native;
}

/** @brief Whether the Adapter of `routine`'s Surface serves it over `t`'s Fortran routines. */
bool adapterRoute(const SymbolTable& t, DenseRoutine routine) {
    return adapterAllowed(t, routine) && t.fortran != nullptr && detail::adapterServes(*t.fortran, routine);
}

/**
 * @brief The one place a provider symbol is looked up, so the test hook counts every dlsym BLASius
 *        makes.
 */
void* lookupSymbol(SymbolTable& t, const std::string& symbol) {
    g_symbol_lookups.fetch_add(1, std::memory_order_relaxed);
    void* fn = detail::providerSymbol(t, symbol.c_str());
    if (fn == nullptr) {
        log(LogLevel::Debug, about(BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE, t.cfg.index_width, t.cfg.lib_path, {}, symbol), "symbol '",
            symbol, "' not found in '", t.cfg.lib_path, "'");
    }
    return fn;
}

/**
 * @brief Entry for `routine`, filling it from the provider's own symbol on first use (a Gap is left
 *        to DispatchTable::fillRoutine).
 *
 * Lock-free: concurrent fillers race on one CAS and every one of them returns the winner's pointer,
 * which is the same address anyway.
 */
void* fillNative(SymbolTable& t, DenseRoutine routine) {
    auto& entry = t.entries[static_cast<std::size_t>(routine)];
    if (void* fn = entry.load(std::memory_order_acquire); fn != nullptr) { return fn; }

    void* fn = lookupSymbol(t, mangleSymbol(detail::routineName(routine), t.cfg));
    if (fn == nullptr) { return nullptr; }
    void* expected = nullptr;
    if (!entry.compare_exchange_strong(expected, fn, std::memory_order_acq_rel, std::memory_order_acquire)) { return expected; }
    return fn;
}

/**
 * @brief The same for a Fortran routine, under the provider's Fortran Symbol mangling: the name the
 *        table prefers, then its own.
 *
 * Null, a Gap, also for a REAL function of an `f2c` provider: it returns a double where the entry
 * point's caller reads a float (ADR 0014).
 */
void* fillNative(SymbolTable& t, FortranRoutine routine) {
    auto& entry = detail::entryOf(t, routine);
    if (void* fn = entry.load(std::memory_order_acquire); fn != nullptr) { return fn; }

    const auto& info = detail::kFortranRoutines[static_cast<std::size_t>(routine)];
    if (info.result == detail::FortranResult::REAL && t.cfg.fortran_returns == config::FortranReturns::F2c) { return nullptr; }
    const auto mangling = config::fortranMangling(t.cfg);
    void* fn = info.prefer.empty() ? nullptr : lookupSymbol(t, mangling.mangle(info.prefer));
    if (fn == nullptr) { fn = lookupSymbol(t, mangling.mangle(info.name)); }
    if (fn == nullptr) { return nullptr; }
    void* expected = nullptr;
    if (!entry.compare_exchange_strong(expected, fn, std::memory_order_acq_rel, std::memory_order_acquire)) { return expected; }
    return fn;
}

/**
 * @brief Entry for `routine` from the provider itself, filling it on first use: its own symbol, or,
 *        for a routine it serves through an Adapter, the routine's composite entry (the Surface's
 *        `lapacke` or `cblas` field decides which may be used).
 *
 * Null when the provider cannot serve the routine: a Gap, left to DispatchTable::fillRoutine.
 */
void* fillServed(SymbolTable& t, DenseRoutine routine) {
    auto& entry = t.entries[static_cast<std::size_t>(routine)];
    if (void* fn = entry.load(std::memory_order_acquire); fn != nullptr) { return fn; }
    if (nativeAllowed(t, routine)) {
        if (void* fn = fillNative(t, routine); fn != nullptr) { return fn; }
    }
    if (!adapterRoute(t, routine)) { return nullptr; }
    void* fn = detail::compositeEntry(t.cfg.index_width, routine);
    void* expected = nullptr;
    if (!entry.compare_exchange_strong(expected, fn, std::memory_order_acq_rel, std::memory_order_acquire)) { return expected; }
    return fn;
}

/**
 * @brief Whether two configurations are one provider identity, and so share one symbol table.
 * @details The library, its Symbol mangling, `lapacke`, `cblas`, the Fortran return convention and
 *          the facts that choose its thread-control setters all count.
 */
bool sameProvider(const config::ProviderConfig& a, const config::ProviderConfig& b) {
    // `lapacke`, `cblas`, the Fortran Symbol mangling and the Fortran return
    // convention are part of the identity: the same library under another
    // LAPACKE or CBLAS source or return convention fills a different table. Two registrations from one
    // object are two providers.
    return a.registered == b.registered && a.preloaded == b.preloaded && a.lib_path == b.lib_path && a.prefix == b.prefix &&
        a.suffix == b.suffix && a.index_width == b.index_width && a.lapacke == b.lapacke && a.cblas == b.cblas &&
        a.fortran_returns == b.fortran_returns && config::fortranMangling(a) == config::fortranMangling(b) &&
        // What prepare reads once to choose the thread-control setters.
        a.thread_control == b.thread_control && a.openmp_family == b.openmp_family && a.threading == b.threading;
}

/**
 * @brief The exported LAPACKE NaN-check pair (lapacke_stubs.cpp), which BLASius serves itself: what
 *        a spec lookup of either returns.
 */
void* servedByBlasiusEntry(DenseRoutine routine, config::IndexWidth width) {
    const bool ilp64 = width == config::IndexWidth::ILP64;
    if (routine == DenseRoutine::LAPACKE_set_nancheck) {
        return reinterpret_cast<void*>(ilp64 ? &blasius_LAPACKE_set_nancheck_64 : &blasius_LAPACKE_set_nancheck);
    }
    return reinterpret_cast<void*>(ilp64 ? &blasius_LAPACKE_get_nancheck_64 : &blasius_LAPACKE_get_nancheck);
}

/**
 * @brief The resolved library path in a provider's pinned-slot identity (lapacke_route.hpp): the
 *        file the loader opened, with symlinks resolved, so two names for one file are one
 *        provider; a registration (static link) is its registering object and its registered name.
 */
std::string pinnedIdentityPath(const SymbolTable& t) {
    if (t.cfg.registered != nullptr) { return t.cfg.lib_path + "#" + t.cfg.registered->name; }
    std::string path = t.cfg.lib_path;
    if (const char* loaded = detail::dl::loaded_path(t.loader.handle()); loaded != nullptr) { path = loaded; }
    std::error_code ec;
    auto canonical = std::filesystem::canonical(path, ec);
    return ec ? path : canonical.string();
}

/** @brief Whether the full-pool Warning was logged: once per process. */
std::atomic<bool> g_pin_refusal_logged{false};

/** @brief Why a pinned entry could not be had: `limit` is PinnedLookup::limit. */
std::string pinRefusalReason(int limit, config::IndexWidth width) {
    return limit == 0 ? std::string{"this build has 0 pinned Adapter entry slots (BLASIUS_ADAPTER_PIN_SLOTS=0)"}
                      : "all " + std::to_string(limit) + " pinned Adapter entry slots at " + widthName(width) +
            " (BLASIUS_ADAPTER_PIN_SLOTS) are taken by other providers";
}

/**
 * @brief The pinned entry of `routine` for the Baseline provider `baseline`, which serves a Gap of
 *        `active` through the Adapter; null, with the pool's one Warning (naming the Baseline
 *        provider), when the pool has no slot for it.
 */
void* baselinePinnedEntry(SymbolTable& baseline, const SymbolTable& active, DenseRoutine routine) {
    const auto path = pinnedIdentityPath(baseline);
    const auto pinned = detail::pinnedEntry(*baseline.fortran, path, routine);
    if (pinned.fn != nullptr) { return pinned.fn; }
    if (!g_pin_refusal_logged.exchange(true, std::memory_order_relaxed)) {
        const auto width = baseline.cfg.index_width;
        log(LogLevel::Warning,
            about(BLASIUS_LOG_EVENT_OTHER, width, active.cfg.lib_path, baseline.cfg.lib_path, detail::routineName(routine)),
            "the baseline provider '", baseline.cfg.lib_path, "' (", widthName(width), ") would serve Gap '", detail::routineName(routine),
            "' through the ", onCblasSurface(routine) ? "CBLAS" : "LAPACKE", " Adapter, but ", pinRefusalReason(pinned.limit, width),
            "; its Adapter Gaps are Unserved (logged once per process)");
    }
    return nullptr;
}

// ---------------------------------------------------------------- prepare steps

/**
 * @brief Why `t`'s library leads back to BLASius, or empty when it doesn't.
 *
 * libblasius_override forwards every call to dispatch, so as a provider it would call itself
 * without end. The same holds for libblasius named with its own prefix, and for a library that only
 * passes either one's symbols on. A drop-in library may have no name probed here, or be what the
 * loader found for a provider that needs a `libblas.so.3`, so it is looked for by its mark.
 */
std::string leadsBack(SymbolTable& t) {
    if (const auto dropin = detail::dropinLibraryIn(t.loader.handle()); !dropin.empty()) {
        return "it is or needs '" + dropin + "', a drop-in library, so BLASius would call itself";
    }
    for (const auto* name : {"cblas_ddot", "cblas_dgemm", "LAPACKE_dgesv"}) {
        auto symbol = mangleSymbol(name, t.cfg);
        const void* fn = detail::providerSymbol(t, symbol.c_str());
        if (fn != nullptr && detail::definedByBlasius(fn)) { return "its '" + symbol + "' is BLASius's own, so BLASius would call itself"; }
    }
    return {};
}

/**
 * @brief Prepare step: open the provider library, or adopt it when it is already mapped. A library
 *        that leads back to BLASius is refused.
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or why the Swap stops with the old provider kept.
 */
Outcome stepOpen(PrepareContext& ctx) {
    // RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE, adopting a provider that is
    // already mapped (provider_isolation.hpp).
    auto& t = ctx.incoming;
    if (t.cfg.registered != nullptr) {
        // Static link: linked into a Consumer and registered at build time,
        // nothing to open (ADR 0003).
        (void)detail::openProvider(ctx);
        log(LogLevel::Info, about(BLASIUS_LOG_EVENT_PROVIDER_OPENED, ctx.width, t.cfg.lib_path), "using registered provider '",
            t.cfg.registered->name, "' (static link from '", t.cfg.lib_path, "', prefix='", t.cfg.prefix, "', suffix='", t.cfg.suffix,
            "', width=", widthName(ctx.width), ")");
        return {};
    }
    g_library_opens.fetch_add(1, std::memory_order_relaxed);
    if (auto opened = detail::openProvider(ctx); !opened) { return opened; }
    if (auto why = leadsBack(t); !why.empty()) {
        log(ctx.best_available ? LogLevel::Info : LogLevel::Warning,
            about(BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE, ctx.width, t.cfg.lib_path), "refusing '", t.cfg.lib_path, "' at ",
            widthName(ctx.width), ": ", why);
        return fail(Status::Unsupported, std::move(why));
    }
    // Let other Surfaces (sparse) that select this file share the handle just
    // opened instead of opening it again.
    providers::shareLibrary(t.cfg.lib_path, t.loader.handle());
    log(LogLevel::Info, about(BLASIUS_LOG_EVENT_PROVIDER_OPENED, ctx.width, t.cfg.lib_path), "opened provider '", t.cfg.lib_path,
        "' (prefix='", t.cfg.prefix, "', suffix='", t.cfg.suffix, "', width=", widthName(ctx.width),
        t.binding == BindingMode::DynamicLink ? ", dynamic link" : "", ")");
    return {};
}

/**
 * @brief The baseline provider's name for a Warning at prepare: the one Gaps would go to, or a
 *        phrase saying there is none.
 */
std::string gapsGoTo(PrepareContext& ctx) {
    const auto name = ctx.table.baselineName(ctx.width);
    return name.empty() ? std::string{"no baseline provider is available, so they are Unserved"}
                        : "served by the baseline provider '" + name + "'";
}

/**
 * @brief Whether `t` serves at least one CBLAS routine, natively or through the Adapter.
 *
 * Two stand-ins answer almost every provider with two lookups; only a provider that has neither is
 * scanned routine by routine, so a Swap pays for the full scan only where the Warning follows.
 */
bool servesAnyCblas(SymbolTable& t) {
    const auto serves = [&t](DenseRoutine routine) {
        if (nativeAllowed(t, routine) && fillNative(t, routine) != nullptr) { return true; }
        return adapterRoute(t, routine);
    };
    if (serves(DenseRoutine::cblas_ddot) || serves(DenseRoutine::cblas_dgemm)) { return true; }
    for (std::size_t i = 0; i < detail::kCblasRoutineCount; ++i) {
        if (serves(static_cast<DenseRoutine>(i))) { return true; }
    }
    return false;
}

/**
 * @brief Log the one Warning for a provider that serves no CBLAS routine on its Slot (ADR 0012):
 *        the Swap succeeds, and every CBLAS routine there is a Gap.
 */
void warnNoCblas(PrepareContext& ctx) {
    auto& t = ctx.incoming;
    const auto source = t.cfg.cblas;
    std::string why;
    if (source != config::CblasSource::Adapter) { why = "no " + mangleSymbol("cblas_ddot", t.cfg); }
    if (source != config::CblasSource::Native) {
        why += why.empty() ? "" : ", ";
        why += detail::adapterBuilt() ? "no Fortran " + config::fortranMangling(t.cfg).mangle("ddot") + " for the CBLAS Adapter"
                                      : std::string{"no CBLAS Adapter in this build"};
    }
    if (ctx.baseline) {
        // Never a failure: the baseline is opened for Gaps, and one that serves
        // no CBLAS leaves its CBLAS Gaps Unserved.
        log(LogLevel::Warning, about(BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE, ctx.width, t.cfg.lib_path), "baseline provider '",
            t.cfg.lib_path, "' (", widthName(ctx.width), ") serves no CBLAS (cblas=", cblasName(source), ": ", why,
            "); the CBLAS Gaps of the active provider are Unserved");
        return;
    }
    log(LogLevel::Warning, about(BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE, ctx.width, t.cfg.lib_path), "provider '", t.cfg.lib_path, "' (",
        widthName(ctx.width), ") serves no CBLAS (cblas=", cblasName(source), ": ", why, "); every CBLAS routine is a Gap on the dense ",
        widthName(ctx.width), " Slot, ", gapsGoTo(ctx));
}

/**
 * @brief Prepare step: attach where the provider's LAPACKE and CBLAS come from (its own symbols, or
 *        the Adapters' Fortran table).
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or why the Swap stops with the old provider kept.
 */
Outcome stepLapackeSource(PrepareContext& ctx) {
    // Where the provider's LAPACKE and CBLAS come from (its `lapacke` and
    // `cblas` fields). Routines resolve lazily, one at a time; this only
    // attaches the Fortran symbol table the Adapters call through and checks
    // that some LAPACKE, and some CBLAS, is there.
    auto& t = ctx.incoming;
    const auto source = t.cfg.lapacke;
    if (source != config::LapackeSource::Adapter) {
        t.nancheck_set = reinterpret_cast<void (*)(int)>(lookupSymbol(t, mangleSymbol("LAPACKE_set_nancheck", t.cfg)));
    }
    // A Baseline provider gets a Fortran table too: a Gap it cannot serve
    // natively goes to a pinned Adapter entry bound to that table, never to a
    // composite entry, which would run on the Active provider.
    // One table serves both Surfaces' Adapters.
    if (source != config::LapackeSource::Native || t.cfg.cblas != config::CblasSource::Native) {
        // The table outlives every lookup through it: both are owned by `t`.
        t.fortran = detail::makeFortranTable(ctx.width, config::fortranMangling(t.cfg), t.cfg.fortran_returns,
                                             [table = &t](const char* symbol) { return lookupSymbol(*table, symbol); });
    }

    // dgetrf stands for the whole Surface: a provider with neither a native
    // LAPACKE_dgetrf nor a Fortran dgetrf (where the source allows each)
    // serves no LAPACKE, and every LAPACKE routine is a Gap.
    const bool native = source != config::LapackeSource::Adapter && fillNative(t, DenseRoutine::LAPACKE_dgetrf) != nullptr;
    const bool fortran = source != config::LapackeSource::Native && t.fortran != nullptr && detail::hasFortranRoutine(*t.fortran, "dgetrf");
    if (native || fortran) {
        if (!servesAnyCblas(t)) { warnNoCblas(ctx); }
        return {};
    }

    std::string why;
    if (source != config::LapackeSource::Adapter) { why = "no " + mangleSymbol("LAPACKE_dgetrf", t.cfg); }
    if (source != config::LapackeSource::Native) {
        why += why.empty() ? "" : ", ";
        why += detail::adapterBuilt() ? "no Fortran " + config::fortranMangling(t.cfg).mangle("dgetrf") + " for the LAPACKE Adapter"
                                      : std::string{"no LAPACKE Adapter in this build"};
    }
    why = "serves no LAPACKE (lapacke=" + std::string{lapackeName(source)} + ": " + why + ")";
    if (ctx.baseline) {
        // Never a failure: the baseline is opened for Gaps, and one that
        // serves no LAPACKE leaves its LAPACKE Gaps Unserved.
        log(LogLevel::Warning, about(BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE, ctx.width, t.cfg.lib_path), "baseline provider '",
            t.cfg.lib_path, "' (", widthName(ctx.width), ") ", why, "; the LAPACKE Gaps of the active provider are Unserved");
        if (!servesAnyCblas(t)) { warnNoCblas(ctx); }
        return {};
    }
    // Never a failure, under on_missing=abort too (ADR 0008: no fail-at-load mode): a Gap aborts when it is called.
    log(LogLevel::Warning, about(BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE, ctx.width, t.cfg.lib_path), "provider '", t.cfg.lib_path, "' (",
        widthName(ctx.width), ") ", why, "; every LAPACKE routine is a Gap on the dense ", widthName(ctx.width), " Slot, ", gapsGoTo(ctx));
    if (!servesAnyCblas(t)) { warnNoCblas(ctx); }
    return {};
}

/**
 * @brief Prepare step: refuse a library that opens but resolves nothing under the stated Symbol mangling.
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or why the Swap stops with the old provider kept.
 */
Outcome stepCheckResponds(PrepareContext& ctx) {
    // A library that opens is not necessarily the library that was meant: an
    // assumed prefix/suffix that the provider does not use resolves nothing.
    // One canonical name from each half of the Surface is enough to tell, and
    // the lookup fills the entry, so it costs nothing later. A provider with
    // Fortran LAPACK only answers with its Fortran dgetrf, whatever its
    // `lapacke`: that name resolving proves its Fortran Symbol mangling. So does
    // a Fortran ddot, for one with Fortran BLAS only.
    auto& t = ctx.incoming;
    // Under cblas=adapter the symbol still proves the mangling, but must not fill the entry: that is the Adapter's.
    if (nativeAllowed(t, DenseRoutine::cblas_ddot) ? fillNative(t, DenseRoutine::cblas_ddot) != nullptr
                                                   : lookupSymbol(t, mangleSymbol("cblas_ddot", t.cfg)) != nullptr) {
        return {};
    }
    if (nativeAllowed(t, DenseRoutine::LAPACKE_dgesv) && fillNative(t, DenseRoutine::LAPACKE_dgesv) != nullptr) { return {}; }
    const auto fortran_dgetrf = config::fortranMangling(t.cfg).mangle("dgetrf");
    const auto fortran_ddot = config::fortranMangling(t.cfg).mangle("ddot");
    const auto has_fortran = [&](const char* base, const std::string& symbol) {
        return t.fortran != nullptr ? detail::hasFortranRoutine(*t.fortran, base) : lookupSymbol(t, symbol) != nullptr;
    };
    // A provider with Fortran BLAS only answers with its Fortran ddot, as one with Fortran LAPACK only answers with dgetrf.
    if (has_fortran("dgetrf", fortran_dgetrf) || has_fortran("ddot", fortran_ddot)) { return {}; }
    if (t.binding == BindingMode::StaticLink) {
        // The table was compiled against the provider's own names, so nothing
        // resolving means nothing was linked: the archive was not linked
        // whole-archive. Every routine is then a Gap (ADR 0003).
        log(LogLevel::Warning, about(BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE, ctx.width, t.cfg.lib_path), "registered provider '",
            t.cfg.registered->name, "' (", widthName(ctx.width), ") from '", t.cfg.lib_path, "' has none of '",
            mangleSymbol("cblas_ddot", t.cfg), "', '", mangleSymbol("LAPACKE_dgesv", t.cfg),
            "' linked; link the provider archive whole-archive. Every routine is a Gap");
        return {};
    }
    log(LogLevel::Info, about(BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE, ctx.width, t.cfg.lib_path), "provider '", t.cfg.lib_path,
        "' opened but resolves no '", mangleSymbol("cblas_ddot", t.cfg), "', '", mangleSymbol("LAPACKE_dgesv", t.cfg), "', '",
        fortran_dgetrf, "' or '", fortran_ddot, "' (prefix/suffix mismatch?)");
    return fail(Status::SymbolNotFound);
}

/** @brief The MKL threading layers mapped in the process: one that runs OpenMP, one that does not. */
struct MklLayers {
    bool omp{false};   /**< libmkl_intel_thread or libmkl_gnu_thread */
    bool other{false}; /**< libmkl_tbb_thread or libmkl_sequential */
};

#ifdef __linux__
/** @brief `dl_iterate_phdr` callback for mappedMklLayers(). */
int collectMklLayers(dl_phdr_info* info, std::size_t /*size*/, void* data) {
    auto& layers = *static_cast<MklLayers*>(data);
    const std::string_view name = info->dlpi_name != nullptr ? info->dlpi_name : "";
    if (name.find("mkl_intel_thread") != std::string_view::npos || name.find("mkl_gnu_thread") != std::string_view::npos) {
        layers.omp = true;
    }
    if (name.find("mkl_tbb_thread") != std::string_view::npos || name.find("mkl_sequential") != std::string_view::npos) {
        layers.other = true;
    }
    return 0;
}
#endif

/** @brief Which MKL threading layers are mapped now (Linux; nothing elsewhere). */
MklLayers mappedMklLayers() {
    MklLayers layers;
#ifdef __linux__
    dl_iterate_phdr(&collectMklLayers, &layers);
#endif
    return layers;
}

/**
 * @brief Whether an MKL provider's threading layer honours a count (INTEL and GNU), not (TBB,
 *        sequential).
 *
 * MKL picks its layer at run time (`MKL_THREADING_LAYER`, and libgomp's presence), so a mapped
 * layer object is authoritative once there is one. Before that the provider's stated OpenMP family
 * and threading say: `omp=none` and `threading=serial` are the layers without OpenMP. The default
 * MKL preset is the INTEL layer.
 */
bool mklHonoursCount(const SymbolTable& t) {
    const auto layers = mappedMklLayers();
    if (layers.omp) { return true; }
    if (layers.other) { return false; }
    return t.cfg.threading != config::ThreadingBackend::Sequential && t.cfg.openmp_family != presets::OpenMpFamily::None;
}

/**
 * @brief Prepare step: find the provider's thread-control family and its setters.
 *
 * The family is the preset's `thread_control` fact, never guessed from symbols. The
 * preset cannot state two things a provider decides for itself, which are read here: an OpenBLAS's
 * build model (`openblas_get_parallel`: 0 sequential, 1 pthreads, 2 OpenMP; distribution builds
 * vary) and MKL's threading layer. A provider with no preset (loaded by path) keeps the symbol
 * probe it had before.
 *
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or why the Swap stops with the old provider kept.
 */
Outcome stepDetectThreadControl(PrepareContext& ctx) {
    auto& t = ctx.incoming;
    const auto lookup = [&t](const char* name, bool mangle) {
        return lookupSymbol(t, mangle ? mangleSymbol(name, t.cfg) : std::string{name});
    };
    const auto fn = [&](const char* name, bool mangle = false) { return reinterpret_cast<void (*)(int)>(lookup(name, mangle)); };
    const auto fnGet = [&](const char* name, bool mangle = false) { return reinterpret_cast<int (*)()>(lookup(name, mangle)); };
    const auto note = [&](const char* what) {
        log(LogLevel::Debug, about(BLASIUS_LOG_EVENT_THREAD_CONTROL, ctx.width, t.cfg.lib_path), "provider '", t.cfg.lib_path, "' ", what);
    };

    auto& tc = t.tc;
    tc = detail::ThreadControlState{};
    tc.kind = ThreadControlKind::None;

    // OpenMP: set the count on the runtime that serves the provider, per calling thread. Never
    // openblas_set_num_threads, which is inert, or hangs in a Consumer's parallel region (0.3.34).
    const auto openmp = [&] {
        const auto runtime = detail::findServingRuntime(t.loader.handle());
        tc.serving_runtime = runtime.path;
        tc.serving_base = runtime.base;
        if (runtime.set == nullptr) {
            note("is OpenMP-threaded but no OpenMP runtime serves it: thread count is not controlled");
            return;
        }
        tc.kind = ThreadControlKind::OpenMP;
        tc.mode = ThreadControlMode::Count;
        tc.thread_set = runtime.set;
        tc.get = runtime.get;
    };
    // The runtime a process-wide family's provider is served by: introspection, and the one-runtime rule.
    const auto reportRuntime = [&] {
        const auto runtime = detail::findServingRuntime(t.loader.handle());
        tc.serving_runtime = runtime.path;
        tc.serving_base = runtime.base;
    };

    // A family the preset names.
    if (t.cfg.thread_control) {
        switch (*t.cfg.thread_control) {
            case presets::ThreadControl::None: break;
            case presets::ThreadControl::Openblas: {
                int model = 1;
                if (auto* parallel = lookup("openblas_get_parallel", true); parallel != nullptr) {
                    model = reinterpret_cast<int (*)()>(parallel)();
                }
                if (model == 0) {
                    note("is a sequential OpenBLAS; it has no threads to control");
                } else if (model == 2) {
                    note("is an OpenMP-threaded OpenBLAS; its openblas_set_num_threads is not used, the OpenMP runtime that serves it is");
                    openmp();
                } else if (auto* set = fn("openblas_set_num_threads", true); set != nullptr) {
                    tc.kind = ThreadControlKind::OpenBLAS;
                    tc.mode = ThreadControlMode::Count;
                    tc.process_set = set;
                    tc.get = fnGet("openblas_get_num_threads", true);
                }
                break;
            }
            case presets::ThreadControl::Mkl:
                if (!mklHonoursCount(t)) {
                    note("runs MKL's TBB or sequential threading layer; its thread count is not controlled");
                    break;
                }
                if (auto* set = fn("MKL_Set_Num_Threads"); set != nullptr) {
                    tc.kind = ThreadControlKind::MKL;
                    tc.mode = ThreadControlMode::Count;
                    tc.process_set = set;
                    tc.get = fnGet("MKL_Get_Max_Threads");
                    reportRuntime();
                }
                break;
            case presets::ThreadControl::Aocl:
                // BLIS and libflame each keep their own count, and some libflame kernels change BLIS's.
                if (auto* set = fn("bli_thread_set_num_threads"); set != nullptr) {
                    tc.kind = ThreadControlKind::Aocl;
                    tc.mode = ThreadControlMode::Count;
                    tc.process_set = set;
                    tc.thread_set = fn("bli_thread_set_num_threads_local");
                    tc.thread_set2 = fn("fla_thread_set_num_threads");
                    tc.thread_get2 = fnGet("fla_thread_get_num_threads");
                    tc.get = fnGet("bli_thread_get_num_threads");
                    reportRuntime();
                }
                break;
            case presets::ThreadControl::Accelerate:
                if (auto* set = lookup("BLASSetThreading", false); set != nullptr) {
                    tc.kind = ThreadControlKind::Accelerate;
                    tc.mode = ThreadControlMode::OnOff;
                    tc.accelerate_set = reinterpret_cast<int (*)(int)>(set);
                }
                break;
            case presets::ThreadControl::Openmp: openmp(); break;
        }
    } else {
        // No preset: the control API the provider exports, in specificity order.
        int model = 1;
        if (auto* parallel = lookup("openblas_get_parallel", true); parallel != nullptr) {
            model = reinterpret_cast<int (*)()>(parallel)();
        }
        if (model == 1 && fn("openblas_set_num_threads", true) != nullptr && fnGet("openblas_get_num_threads", true) != nullptr) {
            tc.kind = ThreadControlKind::OpenBLAS;
            tc.mode = ThreadControlMode::Count;
            tc.process_set = fn("openblas_set_num_threads", true);
            tc.get = fnGet("openblas_get_num_threads", true);
        } else if (model == 0) {
            note("is a sequential OpenBLAS; it has no threads to control");
        } else if (fn("MKL_Set_Num_Threads") != nullptr && fnGet("MKL_Get_Max_Threads") != nullptr) {
            tc.kind = ThreadControlKind::MKL;
            tc.mode = ThreadControlMode::Count;
            tc.process_set = fn("MKL_Set_Num_Threads");
            tc.get = fnGet("MKL_Get_Max_Threads");
        } else if (fn("omp_set_num_threads") != nullptr || model == 2) {
            openmp();
        }
    }
    log(LogLevel::Debug, about(BLASIUS_LOG_EVENT_THREAD_CONTROL, ctx.width, t.cfg.lib_path), "thread control for '", t.cfg.lib_path,
        "': ", tc.kind == ThreadControlKind::None ? "none" : "detected");
    return {};
}

/**
 * @brief Prepare step: attach the Gap fallback, so an entry the provider cannot serve takes the Baseline provider's pointer (ADR 0008).
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or why the Swap stops with the old provider kept.
 */
Outcome stepGapFallback(PrepareContext& ctx) {
    // Attach the Gap fallback: from here on, filling an entry the provider
    // cannot serve takes the Baseline provider's pointer. A provider being
    // opened as the baseline has no fallback of its own (no chaining).
    if (!ctx.baseline) { ctx.incoming.gap_owner = &ctx.table; }
    return {};
}

/**
 * @brief Prepare step: apply the requested thread count to the incoming provider only.
 *
 * Only the process-wide setters run here: one call covers every thread. A per-thread family gets
 * its count from the re-apply hook on each calling thread, once the publish bumps the generation.
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or why the Swap stops with the old provider kept.
 */
Outcome stepApplyThreadCount(PrepareContext& ctx) {
    // Thread settings go to the incoming provider only; the outgoing one may
    // be the same library another component of the process uses for itself.
    if (!ctx.requested_threads) { return {}; }
    auto& t = ctx.incoming;
    if (t.tc.mode == ThreadControlMode::None) {
        log(LogLevel::Info, about(BLASIUS_LOG_EVENT_THREAD_CONTROL, ctx.width, t.cfg.lib_path), "provider '", t.cfg.lib_path,
            "' exposes no thread-control API; requested count ", *ctx.requested_threads, " not applied");
        return {};
    }
    detail::applyProcessWide(t.tc, *ctx.requested_threads);
    return {};
}

/**
 * @brief Prepare step: apply a set `nancheck` to the incoming provider's own LAPACKE.
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or why the Swap stops with the old provider kept.
 */
Outcome stepApplyNancheck(PrepareContext& ctx) {
    // Like the thread count: a set `nancheck` goes to the incoming provider's
    // own LAPACKE (the Adapter's flag is process-wide and already set). Unset,
    // the provider keeps its own default.
    const auto on = ctx.table.nancheck();
    if (on && ctx.incoming.nancheck_set != nullptr) { ctx.incoming.nancheck_set(*on ? 1 : 0); }
    return {};
}

} // namespace

namespace detail {

std::uint64_t symbolLookupCount() { return g_symbol_lookups.load(std::memory_order_relaxed); }

/**
 * @brief Look a symbol up in a provider: its registered table under static link, else the loader.
 * @param t      The provider's table.
 * @param symbol The exact (mangled) name.
 * @return The address, or null.
 */
void* providerSymbol(SymbolTable& t, const char* symbol) {
    if (t.cfg.registered != nullptr) { return t.cfg.registered->find(symbol); }
    return t.loader.loadFunc(symbol);
}

std::uint64_t libraryOpenCount() { return g_library_opens.load(std::memory_order_relaxed); }

namespace {

/**
 * @brief End a call that no provider at all can serve at its width: log an Error, flush, abort.
 * @param width   The call's width.
 * @param routine The name of the routine called.
 */
[[noreturn]] void abortNoProvider(config::IndexWidth width, std::string_view routine) {
    log(LogLevel::Error, about(BLASIUS_LOG_EVENT_NO_PROVIDER, width, {}, {}, routine), "cannot dispatch '", routine, "' (",
        widthName(width), "): no provider available; set ", providerSettings(width), " or load one through the programmatic API");
    flushLogsBeforeAbort();
    std::abort();
}

} // namespace

void syncThreadCount(config::IndexWidth width, SymbolTable& t, std::uint64_t generation) {
    auto& table = DispatchTable::instance();
    // Only the setters that act on the calling thread; the process-wide ones ran at set and publish.
    if (const auto count = table.requestedThreads()) {
        applyOnThisThread(t.tc, *count);
        // A Gap call lands in the Baseline provider, which may be an OpenMP build of its own.
        if (auto* baseline = table.baselineIfOpen(width); baseline != nullptr && baseline != &t) {
            applyOnThisThread(baseline->tc, *count);
        }
    }
    t_thread_generation[slotIndex(width)] = generation;
}

void* resolveStubSlow(config::IndexWidth width, DenseRoutine routine) {
    auto& table = DispatchTable::instance();
    SymbolTable* t = table.activeOrDefault(width);
    if (t == nullptr) { abortNoProvider(width, routineName(routine)); }
    // First use published this table: the call that triggered it is this thread's first through it.
    syncThreadCount(width, *t, g_thread_generation.load(std::memory_order_acquire));
    // An Unserved routine takes its Unserved stub, or aborts, inside fillRoutine.
    return table.fillRoutine(*t, routine, true);
}

void* resolveStubSlow(config::IndexWidth width, FortranRoutine routine) {
    auto& table = DispatchTable::instance();
    SymbolTable* t = table.activeOrDefault(width);
    if (t == nullptr) { abortNoProvider(width, routineName(routine)); }
    syncThreadCount(width, *t, g_thread_generation.load(std::memory_order_acquire));
    return table.fillRoutine(*t, routine);
}

void* fillCompositeSlow(SymbolTable*& t, config::IndexWidth width, DenseRoutine routine) {
    auto& table = DispatchTable::instance();
    if (t == nullptr) { t = table.activeOrDefault(width); }
    if (t == nullptr) { abortNoProvider(width, routineName(routine)); }
    return table.fillRoutine(*t, routine, true);
}

} // namespace detail

DispatchTable::DispatchTable() : DispatchTable(own_active_, nullptr, {}) {}

DispatchTable::DispatchTable(config::resolver_options options) : DispatchTable(own_active_, nullptr, std::move(options)) {}

DispatchTable::DispatchTable(config::resolver& resolver) : DispatchTable(own_active_, &resolver, {}) {}

DispatchTable::DispatchTable(detail::ActiveTables& active, config::resolver* shared, config::resolver_options options) :
    own_resolver_(shared == nullptr ? std::make_unique<config::resolver>(std::move(options)) : nullptr),
    resolver_(shared != nullptr ? *shared : *own_resolver_),
    active_(active),
    steps_{
        {.name = "refuse_conflicts",      .every_swap = false, .run = &detail::stepRefuseConflicts},
        {.name = "open",                  .every_swap = false, .run = &stepOpen                   },
        {.name = "lapacke_source",        .every_swap = false, .run = &stepLapackeSource          },
        {.name = "check_responds",        .every_swap = false, .run = &stepCheckResponds          },
        {.name = "detect_thread_control", .every_swap = false, .run = &stepDetectThreadControl    },
        {.name = "apply_thread_count",    .every_swap = true,  .run = &stepApplyThreadCount       },
        {.name = "apply_nancheck",        .every_swap = true,  .run = &stepApplyNancheck          },
} {
    detail::installIsolationSteps(*this);
    // The Gap fallback attaches through the same hook other work uses.
    (void)insertPrepareStep("detect_thread_control", {.name = "gap_fallback", .every_swap = false, .run = &stepGapFallback});
}

providers::DiscoveryContext DispatchTable::discoveryContext() const {
    auto ctx = discovery_;
    if (!ctx.env) {
        ctx.env = [this](const char* name) { return resolver_.env(name); };
    }
    return ctx;
}

std::vector<config::ProviderConfig> DispatchTable::candidates(const config::provider_choice& choice, config::IndexWidth width) const {
    // Through the `preload` source when the choice selects it.
    return candidatesFor(choice, width).list;
}

void DispatchTable::setDiscovery(providers::DiscoveryContext ctx) { discovery_ = std::move(ctx); }

DispatchTable::~DispatchTable() {
    // A private table owns its Slots; unpublish before the retained tables go.
    for (auto& p : active_.dense) {
        p.store(nullptr, std::memory_order_release);
    }
    // And free the pinned slots its tables hold (lapacke_route.hpp).
    for (const auto& s : slots_) {
        for (const auto& t : s.retained) {
            if (t->fortran != nullptr) { detail::releasePinned(*t->fortran); }
        }
        // Baseline tables too, each with a slot of its own once a Gap used it.
        if (s.baseline_owner != nullptr && s.baseline_owner->fortran != nullptr) { detail::releasePinned(*s.baseline_owner->fortran); }
        for (const auto& t : s.baseline_retired) {
            if (t->fortran != nullptr) { detail::releasePinned(*t->fortran); }
        }
    }
}

DispatchTable& DispatchTable::instance() {
    // Leaked on purpose: stubs may be called from other static destructors or
    // from threads still running at exit, and the provider tables they read
    // must outlive all of them.
    static auto* table = [] {
        auto* t = new DispatchTable(detail::g_active_tables, &config::process_resolver(), {});
        t->setFirstUseHook(&detail::processFirstUse, nullptr);
        // A child of fork() re-applies the requested count on its one thread.
        detail::registerForkHandler();
        return t;
    }();
    return *table;
}

void DispatchTable::setFirstUseHook(FirstUseHook hook, void* context) {
    std::scoped_lock lk(first_use_mtx_);
    first_use_hook_ = hook;
    first_use_context_ = context;
}

void DispatchTable::ensureFirstUse() {
    if (first_use_done_.load(std::memory_order_acquire)) { return; }
    FirstUseHook hook = nullptr;
    void* context = nullptr;
    {
        std::scoped_lock lk(first_use_mtx_);
        if (first_use_done_.load(std::memory_order_acquire)) { return; }
        // The process-wide fields freeze here.
        const auto pc = resolver_.resolve_process();
        applyOnMissing(pc.on_missing.value == config::on_missing::abort ? OnMissing::Abort : OnMissing::Baseline);
        applyFortranUnserved(pc.fortran_unserved.value);
        // Set or unset: unset leaves providers and the Adapter's netlib default alone.
        // No provider of this table is prepared yet, so the prepare step applies it.
        if (pc.nancheck.value) {
            const bool on = *pc.nancheck.value == config::nancheck::on;
            nancheck_.store(on ? 1 : 0);
            detail::setAdapterNancheck(on);
        }
        if (pc.threads.value) {
            const auto n = *pc.threads.value;
            // 0 is the physical cores in the affinity mask, worked out now.
            if (requested_threads_.load() == kNoThreadRequest && n <= std::numeric_limits<int>::max()) {
                requested_threads_.store(n == 0 ? detail::physicalCoresInAffinity() : static_cast<int>(n));
                detail::bumpThreadGeneration();
            }
        }
        if (pc.log.value) {
            if (const auto level = parseLogLevel(*pc.log.value)) {
                setLogLevel(*level);
            } else {
                log(LogLevel::Info, {.event = BLASIUS_LOG_EVENT_CONFIG_IGNORED}, "log = '", *pc.log.value,
                    "' names no level; the level is unchanged");
            }
        }
        // A source that was not compiled in is a configuration error: say
        // which CMake option compiles it in. It is not used.
        if (const auto missing = detail::uncompiledPreloadNote(pc.preload.value); !missing.empty()) {
            log(LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_CONFIG_IGNORED}, missing, " (", describeSource(pc.preload.prov),
                "); it is not used");
        }
        hook = first_use_hook_;
        context = first_use_context_;
        first_use_done_.store(true, std::memory_order_release);
        // Registrations that ran before the library was in use logged nothing yet.
        providers::flushLog();
    }
    // Outside every lock: the eager load re-enters this table and SparseSlots.
    if (hook != nullptr) { hook(context); }
}

void DispatchTable::setOnMissing(OnMissing mode) {
    (void)resolver_.on_missing(config::tier::application,
                               mode == OnMissing::Abort ? config::on_missing::abort : config::on_missing::baseline);
    applyOnMissing(mode);
}

SymbolTable* DispatchTable::active(config::IndexWidth width) const {
    return active_.dense[detail::slotIndex(width)].load(std::memory_order_acquire);
}

std::optional<int> DispatchTable::requestedThreads() const {
    const int n = requested_threads_.load();
    return n == kNoThreadRequest ? std::nullopt : std::optional<int>{n};
}

Outcome DispatchTable::prepare(SymbolTable& incoming, bool first_prepare, bool baseline, bool best_available) {
    const auto width = incoming.cfg.index_width;
    PrepareContext ctx{
        .width = width,
        .incoming = incoming,
        .table = *this,
        .baseline = baseline,
        .first_prepare = first_prepare,
        .requested_threads = requestedThreads(),
        .prepared = prepared_,
        .best_available = best_available,
    };
    const auto started = std::chrono::steady_clock::now();
    for (const auto& step : steps_) {
        if (!step.every_swap && !ctx.first_prepare) { continue; }
        const auto stepped = step.run(ctx);
        if (!stepped) {
            const auto status = stepped.error().status;
            const std::string detail = stepped.error().detail.empty() ? "" : ": " + stepped.error().detail;
            if (baseline) {
                log(LogLevel::Info, about(BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE, width, {}, incoming.cfg.lib_path), "baseline candidate '",
                    incoming.cfg.lib_path, "' (", widthName(width), ") failed at prepare step '", step.name, "' (", to_string(status),
                    detail, ")");
            } else {
                const auto* old = active(width);
                log(LogLevel::Info, about(BLASIUS_LOG_EVENT_SWAP, width, incoming.cfg.lib_path), "swap ", widthName(width), " to '",
                    incoming.cfg.lib_path, "' failed at prepare step '", step.name, "' (", to_string(status), detail, "); keeping ",
                    old != nullptr ? "'" + old->cfg.lib_path + "'" : std::string{"no provider"});
            }
            if (first_prepare) {
                // A fresh table is dropped by the caller, never having been
                // visible; so is the reservation refuse_conflicts made for it.
                std::scoped_lock reg(prepared_.mtx);
                std::erase_if(prepared_.entries, [&](const detail::PreparedProvider& p) { return p.table == &incoming; });
            }
            return fail(status, std::string{step.name} + ": " + to_string(status) + detail);
        }
    }
    if (first_prepare) {
        incoming.isolation.prepare_ns = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - started).count());
        const auto& iso = incoming.isolation;
        log(LogLevel::Info,
            about(BLASIUS_LOG_EVENT_SWAP, width, baseline ? std::string_view{} : std::string_view{incoming.cfg.lib_path},
                  baseline ? std::string_view{incoming.cfg.lib_path} : std::string_view{}),
            "prepared '", incoming.cfg.lib_path, "' (", widthName(width), ") in ", iso.prepare_ns / 1000, " us: open ", iso.open_ns / 1000,
            ", prime ", iso.prime_ns / 1000, ", rebind ", iso.rebind_ns / 1000, " (", iso.rebound_slots, " slots), init ",
            iso.init_ns / 1000);
    }
    return {};
}

expected<SymbolTable*, Failure> DispatchTable::prepareRetainedLocked(const config::ProviderConfig& cfg, bool best_available) {
    auto& s = slot(cfg.index_width);

    // A provider prepared here before is used as it is: its table keeps every
    // entry it filled, and only the every-swap steps run again.
    SymbolTable* incoming = nullptr;
    std::unique_ptr<SymbolTable> fresh;
    for (const auto& t : s.retained) {
        if (sameProvider(t->cfg, cfg)) {
            incoming = t.get();
            break;
        }
    }
    if (incoming == nullptr) {
        fresh = std::make_unique<SymbolTable>();
        fresh->cfg = cfg;
        incoming = fresh.get();
    }

    // A failure drops a fresh table here, never having been visible.
    if (auto prepared = prepare(*incoming, fresh != nullptr, false, best_available); !prepared) {
        return unexpected{std::move(prepared.error())};
    }

    if (fresh != nullptr) { s.retained.push_back(std::move(fresh)); }
    return incoming;
}

SwapResult DispatchTable::swapLocked(const config::ProviderConfig& cfg, const config::caller_info& who, bool best_available) {
    auto& s = slot(cfg.index_width);

    auto prepared = prepareRetainedLocked(cfg, best_available);
    if (!prepared) {
        s.last_failure_status = prepared.error().status;
        s.last_failure = prepared.error().detail;
        return unexpected{std::move(prepared.error())};
    }
    SymbolTable* const incoming = *prepared;

    // Part of prepare: the read-only Consumer scan, after the open (which may
    // map objects) and before the publish. It never fails the Swap.
    auto bypasses = detail::bypassesAt(cfg.index_width);
    if (incoming->binding == BindingMode::Preload) {
        // A preload under the `preload` source is the Active provider itself:
        // a Consumer bound to it reaches the provider BLASius dispatches to,
        // so it is no Bypass (ADR 0009).
        std::erase_if(bypasses, [&](const BypassEntry& b) { return detail::sameObjectPath(b.object, incoming->cfg.lib_path); });
    }

    auto& active = active_.dense[detail::slotIndex(cfg.index_width)];
    const SymbolTable* old = active.exchange(incoming, std::memory_order_acq_rel);
    // After the table store: a thread that sees the new generation sees the new table, and re-applies
    // the requested count to it, which matters for a swap back to a retained provider whose count is stale.
    detail::bumpThreadGeneration();
    s.swaps.fetch_add(1, std::memory_order_relaxed);
    s.bypasses = std::move(bypasses);
    log(LogLevel::Info, about(BLASIUS_LOG_EVENT_SWAP, cfg.index_width, cfg.lib_path), "swapped ", widthName(cfg.index_width), " from ",
        old != nullptr ? "'" + old->cfg.lib_path + "'" : "no provider", " to '", cfg.lib_path, "'", discoveredText(*incoming),
        who.empty() ? std::string{} : " (requested by " + who.describe() + ")");
    if (s.bypasses.empty()) { return Published::Clean; }
    std::string list;
    for (const auto& b : s.bypasses) {
        list += (list.empty() ? "" : "; ") + b.consumer + " -> " + b.object + " (" + std::to_string(b.routines) +
            (b.routines == 1 ? " routine)" : " routines)");
    }
    log(LogLevel::Warning, about(BLASIUS_LOG_EVENT_BYPASS, cfg.index_width, cfg.lib_path), "swapped ", widthName(cfg.index_width), " to '",
        cfg.lib_path, "', but ", s.bypasses.size(), s.bypasses.size() == 1 ? " Consumer Bypasses" : " Consumers Bypass",
        " BLASius at this width; the Swap does not reach those calls: ", list);
    return Published::WithBypass;
}

SwapResult DispatchTable::swap(const config::ProviderConfig& cfg, const config::caller_info& who) {
    if (cfg.lib_path.empty()) { return fail(Status::InvalidConfig); }
    ensureFirstUse();
    SwapResult result = Published::Clean;
    {
        std::scoped_lock lk(slot(cfg.index_width).mtx);
        result = swapLocked(cfg, who);
    }
    if (result) { recordSwap(cfg, who); }
    return result;
}

void DispatchTable::recordSwap(const config::ProviderConfig& cfg, const config::caller_info& who) {
    const auto w = detail::resolverWidth(cfg.index_width);
    const auto spec = specOf(cfg);
    const auto out = resolver_.provider(config::tier::application, config::make_slot(config::surface::dense, w), spec.view(), who);
    if (out.code != status::ok) {
        log(LogLevel::Debug, about(BLASIUS_LOG_EVENT_SWAP, cfg.index_width, cfg.lib_path), "swap to '", cfg.lib_path,
            "' not recorded in the configuration: ", static_cast<int>(out.code));
    }
    (void)resolver_.resolve(config::surface::dense, w);
}

SwapResult DispatchTable::swapTo(config::IndexWidth width, const config::provider_choice& choice, const config::caller_info& who) {
    ensureFirstUse();
    std::scoped_lock lk(slot(width).mtx);
    if (choice.is_auto) {
        // A Swap to the best available provider: the search over the Slot's
        // auto_order as it is now, ending at the Baseline provider.
        auto sc = resolver_.view(config::surface::dense, detail::resolverWidth(width));
        sc.provider = choice;
        if (const auto published = bestAvailableLocked(width, sc, who)) { return *published; }
        return defaultSearchLocked(width, who);
    }
    const auto found = candidatesFor(choice, width);
    if (found.list.empty()) {
        if (!found.detail.empty()) {
            const auto* old = active(width);
            const auto text = choice.stated.to_string();
            log(LogLevel::Info, about(BLASIUS_LOG_EVENT_SWAP, width, text), "swap ", widthName(width), " to '", text, "' failed (",
                to_string(found.status), ": ", found.detail, "); keeping ",
                old != nullptr ? "'" + old->cfg.lib_path + "'" : std::string{"no provider"});
            auto& s = slot(width);
            s.last_failure_status = found.status;
            s.last_failure = found.detail;
        }
        return fail(found.status, found.detail);
    }
    SwapResult result = fail(Status::InvalidConfig);
    for (const auto& candidate : found.list) {
        result = swapLocked(candidate, who);
        if (result) { return result; }
    }
    return result;
}

std::optional<Published> DispatchTable::bestAvailableLocked(config::IndexWidth width, const config::slot_config& sc,
                                                            const config::caller_info& who) {
    // The spec as written on `auto`, keys and all ("auto,threading=serial").
    const auto& stated = sc.provider.stated;
    const auto written = stated.to_string();
    const auto key = std::string{"dense."} + widthName(width) + ".provider = " + (written.empty() ? std::string{"auto"} : written);
    std::string order;
    for (const auto& word : sc.auto_order) {
        order += (order.empty() ? "" : ",") + word;
    }
    log(LogLevel::Info, about(BLASIUS_LOG_EVENT_AUTO_SEARCH, width, "auto"), key, " (", describeSource(sc.provider.prov),
        "): Best-available search over auto_order '", order, "' (", describeSource(sc.auto_order_prov), ")");

    const auto w = detail::resolverWidth(width);
    for (const auto& word : sc.auto_order) {
        // Each word through the discovery and prepare a named word gets, with
        // the keys written on `auto`: `auto,threading=serial`
        // is the best available provider, serial. A word that cannot honour a
        // key finds nothing, or fails to prepare, and is skipped.
        provider_spec spec;
        spec.name = word;
        spec.threading = stated.threading;
        spec.omp = stated.omp;
        spec.binding = stated.binding;
        spec.lapacke = stated.lapacke;
        spec.cblas = stated.cblas;
        spec.fortran_returns = stated.fortran_returns;
        const auto choice = resolver_.preview(config::field::provider, config::make_slot(config::surface::dense, w), w, spec);
        if (!choice) {
            log(LogLevel::Info, about(BLASIUS_LOG_EVENT_AUTO_SEARCH, width, word), key, ": skipping '", word, "' (not a provider word)");
            continue;
        }
        // `preload` in the order goes through the preload source, as a named
        // `preload` does, and says why it yielded nothing.
        const auto found = candidatesFor(*choice, width);
        if (found.list.empty()) {
            std::string why;
            if (!found.detail.empty()) {
                why = std::string{to_string(found.status)} + ": " + found.detail;
            } else {
                why = "not found";
                if (stated.binding == blasius::binding::static_link) {
                    why += ": no provider is registered under that name (binding=static_link)";
                } else if (const auto searched = providers::searchedFor(*choice, width, discovery_.platform, discoveryContext());
                           !searched.empty()) {
                    why += ": " + searched;
                }
            }
            log(LogLevel::Info, about(BLASIUS_LOG_EVENT_AUTO_SEARCH, width, word), key, ": skipping '", word, "' (", why, ")");
            continue;
        }
        Status last = Status::InvalidConfig;
        for (const auto& candidate : found.list) {
            const auto swapped = swapLocked(candidate, who, true);
            if (swapped) {
                log(LogLevel::Info, about(BLASIUS_LOG_EVENT_AUTO_SEARCH, width, candidate.lib_path), key, ": '", word, "' won (",
                    widthName(width), " on '", candidate.lib_path, "')");
                return *swapped;
            }
            last = swapped.error().status;
        }
        const auto& failure = slot(width).last_failure;
        log(LogLevel::Info, about(BLASIUS_LOG_EVENT_AUTO_SEARCH, width, word), key, ": skipping '", word, "' (",
            failure.empty() ? std::string{to_string(last)} : failure, ")");
    }
    log(LogLevel::Info, about(BLASIUS_LOG_EVENT_AUTO_SEARCH, width, "auto"), key, ": ",
        order.empty() ? std::string{"auto_order is empty"} : "no word of '" + order + "' could be used", "; using the Baseline provider");
    return std::nullopt;
}

DispatchTable::Candidates DispatchTable::candidatesFor(const config::provider_choice& choice, config::IndexWidth width) const {
    if (!detail::selectsPreload(choice)) {
        return {
            .list = providers::candidatesFor(choice, width, discovery_.platform, discoveryContext()),
            .status = Status::InvalidConfig,
            .detail = {},
        };
    }
    auto pick = detail::pickPreload(choice, width, preloadFlags());
    if (!ok(pick.status)) { return {.list = {}, .status = pick.status, .detail = std::move(pick.detail)}; }
    log(LogLevel::Info, about(BLASIUS_LOG_EVENT_PROVIDER_OPENED, width, pick.provider.lib_path), "preload source: ", widthName(width),
        " from '", pick.provider.lib_path, "' (prefix='", pick.provider.prefix, "', suffix='", pick.provider.suffix, "'",
        pick.provider.provider.empty() ? "" : ", preset " + pick.provider.provider, ")");
    return {.list = {std::move(pick.provider)}, .status = Status::Ok, .detail = {}};
}

unsigned DispatchTable::preloadFlags() const { return resolver_.process_view().preload.value; }

void DispatchTable::notePreloadOffState() {
    if (preload_off_noted_.load(std::memory_order_relaxed)) { return; }
    const unsigned flags = preloadFlags();
    const unsigned on = flags & detail::compiledPreloadSources();
    bool selected = false;
    for (const auto w : {config::width::lp64, config::width::ilp64}) {
        selected = selected || detail::selectsPreload(resolver_.view(config::surface::dense, w).provider);
    }
    if (on != 0 && selected) { return; }
    if (preload_off_noted_.exchange(true)) { return; }
    const auto objects = detail::preloadsDefiningDenseNames();
    if (objects.empty()) { return; }
    std::string names;
    for (const auto& o : objects) {
        names += (names.empty() ? "'" : ", '") + o + "'";
    }
    std::string why;
    if (on == 0) {
        const auto missing = detail::uncompiledPreloadNote(flags);
        why = missing.empty() ? std::string{"the preload source is off (preload = none)"} : missing;
    } else {
        why = "no dense Slot selects the preload source (provider = preload)";
    }
    log(LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_BYPASS}, "preloaded ", names, objects.size() == 1 ? " defines" : " define",
        " dense names, but ", why, ", so BLASius does not dispatch to ", objects.size() == 1 ? "it" : "them",
        ". A Consumer whose standard names bind to a preload Bypasses BLASius; the Consumer scan lists them (blasius_get_bypasses)");
}

SwapResult DispatchTable::resolveSlotLocked(config::IndexWidth width) {
    // First use of the Slot: its configuration freezes here.
    const auto sc = resolver_.resolve(config::surface::dense, detail::resolverWidth(width));
    notePreloadOffState();
    const auto& p = sc.provider;
    const auto key = std::string{"dense."} + widthName(width) + ".provider";
    if (p.is_auto) {
        if (const auto published = bestAvailableLocked(width, sc, {})) { return *published; }
    } else if (!p.from_default_search) {
        const auto text = p.stated.to_string();
        const auto found = candidatesFor(p, width);
        Status last = found.status;
        if (!found.detail.empty()) {
            auto& s = slot(width);
            s.last_failure_status = found.status;
            s.last_failure = found.detail;
        }
        for (const auto& candidate : found.list) {
            const auto swapped = swapLocked(candidate, {});
            if (swapped) { return swapped; }
            last = swapped.error().status;
        }
        // The preload source says why it yielded nothing. A word that
        // discovery found nothing for (or that this platform does not offer)
        // is unavailable: say where it looked.
        std::string why = to_string(last);
        if (!found.detail.empty()) {
            why += ": " + found.detail;
        } else if (found.list.empty()) {
            if (auto searched = providers::searchedFor(p, width, discovery_.platform, discoveryContext()); !searched.empty()) {
                why = "not found: " + searched;
            }
        }
        if (onMissing() == OnMissing::Abort) {
            log(LogLevel::Error, about(BLASIUS_LOG_EVENT_NO_PROVIDER, width, text), key, " = '", text, "' (", describeSource(p.prov),
                ") could not be used (", why, ") and on_missing=abort");
            return fail(Status::NoProvider);
        }
        // Sent after the Default search, so the record names the Baseline
        // provider that took over (none when the search failed too). The
        // Slot mutex holds it back until then anyway.
        auto result = defaultSearchLocked(width, {});
        const auto* served = active(width);
        log(LogLevel::Warning, about(BLASIUS_LOG_EVENT_PROVIDER_SUBSTITUTED, width, text, served != nullptr ? served->cfg.lib_path : ""),
            key, " = '", text, "' (", describeSource(p.prov), ") could not be used (", why, "); falling back to the Default search");
        return result;
    }
    return defaultSearchLocked(width, {});
}

SwapResult DispatchTable::defaultSearchLocked(config::IndexWidth width, const config::caller_info& who) {
    // Default search: the Baseline provider, then the Shipped baseline. No
    // system probing: anything else is reached only by naming it.
    auto plan = baselinePlan(width, false);
    std::vector<config::ProviderConfig> candidates = std::move(plan.configured);
    for (auto& c : plan.floor) {
        if (std::ranges::none_of(candidates, [&](const auto& e) { return e.lib_path == c.lib_path; })) {
            candidates.push_back(std::move(c));
        }
    }
    for (const auto& candidate : candidates) {
        if (auto swapped = swapLocked(candidate, who)) { return swapped; }
    }
    const auto* width_name = width == config::IndexWidth::ILP64 ? "ILP64" : "LP64";
    if (!providers::hasShippedBaseline(width)) {
        log(LogLevel::Error, about(BLASIUS_LOG_EVENT_NO_PROVIDER, width), "no ", width_name,
            " provider is configured and this build has no Shipped baseline (BLASIUS_BASELINE_LINK=none), so nothing is probed; set ",
            providerSettings(width), " or load a provider through the programmatic API");
    } else {
        std::string looked;
        for (const auto& candidate : candidates) {
            looked += (looked.empty() ? "'" : ", '") + candidate.lib_path + "'";
        }
        log(LogLevel::Error, about(BLASIUS_LOG_EVENT_NO_PROVIDER, width), "no ", width_name,
            " provider could be loaded: the Shipped baseline was not found or did not load (tried ",
            looked.empty() ? "nothing: the location of libblasius is unknown" : looked, "); reinstall BLASius, or set ",
            providerSettings(width), " to a provider");
    }
    return fail(Status::NoProvider);
}

SwapResult DispatchTable::loadDefaultProvider(config::IndexWidth width) {
    ensureFirstUse();
    std::scoped_lock lk(slot(width).mtx);
    return resolveSlotLocked(width);
}

SymbolTable* DispatchTable::activeOrDefault(config::IndexWidth width) {
    ensureFirstUse();
    if (auto* t = active(width); t != nullptr) { return t; }
    std::scoped_lock lk(slot(width).mtx);
    // Another thread may have published while this one waited.
    if (auto* t = active(width); t != nullptr) { return t; }
    (void)resolveSlotLocked(width);
    return active(width);
}

expected<void, Status> DispatchTable::ensureProvider(config::IndexWidth width) {
    if (activeOrDefault(width) == nullptr) { return unexpected{Status::NoProvider}; }
    return {};
}

namespace {

/**
 * @brief A lookup's answer for a routine `t` serves through the Adapter: the provider's pinned
 *        entry, or Unsupported with one Warning per process when the pool has no slot for it.
 */
Lookup pinnedLookup(SymbolTable& t, std::string_view base_name, DenseRoutine routine) {
    const auto path = pinnedIdentityPath(t);
    const auto pinned = detail::pinnedEntry(*t.fortran, path, routine);
    if (pinned.fn != nullptr) { return {.status = Status::Ok, .fn = pinned.fn}; }

    const auto width = t.cfg.index_width;
    const std::string why = pinRefusalReason(pinned.limit, width);
    if (!g_pin_refusal_logged.exchange(true, std::memory_order_relaxed)) {
        log(LogLevel::Warning, about(BLASIUS_LOG_EVENT_OTHER, width, t.cfg.lib_path, {}, base_name), "lookup of '", base_name, "' on '",
            path, "' (", widthName(width), ") is served by the ", onCblasSurface(routine) ? "CBLAS" : "LAPACKE", " Adapter, but ", why,
            "; lookups of Adapter routes on further providers return BLASIUS_STATUS_UNSUPPORTED, while calls through the stubs are "
            "unaffected (logged once per process)");
    }
    return {
        .status = Status::Unsupported,
        .fn = nullptr,
        .detail = "'" + std::string{base_name} + "' is served by the " + (onCblasSurface(routine) ? "CBLAS" : "LAPACKE") + " Adapter on '" +
            t.cfg.lib_path + "', and " + why,
    };
}

} // namespace

Lookup DispatchTable::lookupIn(SymbolTable& t, std::string_view base_name) {
    void* fn = nullptr;
    if (const auto routine = detail::findDenseRoutine(base_name)) {
        if (detail::servedByBlasius(*routine)) { return {.status = Status::Ok, .fn = servedByBlasiusEntry(*routine, t.cfg.index_width)}; }
        bool unserved = false;
        fn = fillRoutine(t, *routine, false, &unserved);
        if (unserved || (fn != nullptr && fn == detail::unservedStub(*routine, t.cfg.index_width))) {
            // Unserved: there is nothing to point at, and the stub a call has
            // stored is not a routine.
            return {.status = Status::Unserved, .fn = nullptr};
        }
        if (fn != nullptr && fn == detail::compositeEntry(t.cfg.index_width, *routine)) {
            // A composite entry follows the Active provider, so a lookup
            // returns the provider's pinned entry instead (ADR 0005). Any route
            // that ends in the Adapter has a composite entry, so this is the
            // one place it is decided.
            return pinnedLookup(t, base_name, *routine);
        }
    } else {
        fn = lookupSymbol(t, mangleSymbol(base_name, t.cfg));
    }
    return {.status = fn != nullptr ? Status::Ok : Status::SymbolNotFound, .fn = fn};
}

Lookup DispatchTable::lookup(std::string_view base_name, config::IndexWidth width) {
    // One acquire load pins the provider: the table it names is never freed
    // and never changes an entry once filled, so a Swap after this line
    // cannot move the pointer returned. An empty Slot resolves first, as a call would.
    // BLASius's own routines need no provider, as their stubs need none.
    if (const auto routine = detail::findDenseRoutine(base_name); routine && detail::servedByBlasius(*routine)) {
        return {.status = Status::Ok, .fn = servedByBlasiusEntry(*routine, width)};
    }
    auto* t = activeOrDefault(width);
    if (t == nullptr) { return {.status = Status::NoProvider}; }
    return lookupIn(*t, base_name);
}

Lookup DispatchTable::lookupRaw(std::string_view symbol_name, config::IndexWidth width) {
    auto* t = activeOrDefault(width);
    if (t == nullptr) { return {.status = Status::NoProvider}; }
    void* fn = lookupSymbol(*t, std::string{symbol_name});
    return {.status = fn != nullptr ? Status::Ok : Status::SymbolNotFound, .fn = fn};
}

Lookup DispatchTable::lookupNamed(const config::ProviderConfig& provider, std::string_view base_name) {
    if (provider.lib_path.empty()) { return {.status = Status::InvalidConfig}; }
    ensureFirstUse();

    expected<SymbolTable*, Failure> prepared = nullptr;
    {
        // The prepare of a Swap, minus the publish, the Swap counter and the
        // Slot's failure record: the Active provider is not the subject.
        std::scoped_lock lk(slot(provider.index_width).mtx);
        prepared = prepareRetainedLocked(provider);
    }
    if (!prepared) { return {.status = prepared.error().status, .fn = nullptr, .detail = std::move(prepared.error().detail)}; }

    // Retained tables are never freed, and entries fill lock-free.
    return lookupIn(**prepared, base_name);
}

Lookup DispatchTable::lookupNamed(const config::provider_choice& choice, config::IndexWidth width, std::string_view base_name) {
    ensureFirstUse();
    SymbolTable* table = nullptr;
    Lookup failed{.status = Status::InvalidConfig};
    {
        // As swapTo(), minus the publish: the first candidate that prepares.
        std::scoped_lock lk(slot(width).mtx);
        const auto found = candidatesFor(choice, width);
        if (found.list.empty()) { failed = {.status = found.status, .fn = nullptr, .detail = found.detail}; }
        for (const auto& candidate : found.list) {
            auto prepared = prepareRetainedLocked(candidate);
            if (prepared) {
                table = *prepared;
                break;
            }
            failed = {.status = prepared.error().status, .fn = nullptr, .detail = std::move(prepared.error().detail)};
        }
    }
    if (table == nullptr) { return failed; }
    // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDelete): prepareRetainedLocked moves a fresh table into the retained list, never freed
    return lookupIn(*table, base_name);
}

ThreadControlKind DispatchTable::threadControlKind(config::IndexWidth width) {
    auto* t = active(width);
    return t != nullptr ? t->tc.kind : ThreadControlKind::Unknown;
}

expected<void, Status> DispatchTable::setNumThreads(int num_threads, config::IndexWidth width) {
    std::scoped_lock lk(slot(width).mtx);
    // The Baseline provider serving this width's Gaps follows the same count.
    applyThreadsToBaseline(width, num_threads);
    auto* t = active(width);
    if (t == nullptr) { return unexpected{Status::NoProvider}; }
    if (t->tc.mode == ThreadControlMode::None) { return unexpected{Status::SymbolNotFound}; }
    detail::applyProcessWide(t->tc, num_threads);
    detail::applyOnThisThread(t->tc, num_threads);
    return {};
}

expected<void, Status> DispatchTable::setNumThreads(int num_threads) {
    // An Application override of `threads`, so the configuration reports it.
    if (num_threads >= 0) { (void)resolver_.threads(config::tier::application, num_threads); }
    return applyNumThreads(num_threads);
}

expected<void, Status> DispatchTable::applyNumThreads(int num_threads) {
    // 0 asks for the physical cores in the process's affinity mask, worked out now.
    const int count = num_threads == 0 ? detail::physicalCoresInAffinity() : num_threads;

    // Record first, then apply under each Slot's lock. A Swap prepares under
    // that same lock, so it either reads the new count itself or publishes
    // before this loop reaches its Slot and gets the count applied here.
    requested_threads_.store(count);
    detail::registerForkHandler();

    bool any_active = false;
    bool any_applied = false;
    for (const auto width : {config::IndexWidth::LP64, config::IndexWidth::ILP64}) {
        const auto applied = setNumThreads(count, width);
        if (!applied && applied.error() == Status::NoProvider) { continue; }
        any_active = true;
        if (applied) { any_applied = true; }
    }
    // Every thread re-applies from its next call (the per-thread families); after the record above.
    detail::bumpThreadGeneration();
    if (any_active && !any_applied) { return unexpected{Status::SymbolNotFound}; }
    return {};
}

int DispatchTable::getNumThreads() {
    if (const auto count = requestedThreads()) { return *count; }
    // Nothing recorded: before first use the configuration may already hold a count (BLASIUS_THREADS,
    // the file, a Consumer default); read it without freezing or loading anything.
    if (!first_use_done_.load(std::memory_order_acquire)) {
        const auto pc = resolver_.process_view();
        if (pc.threads.value && *pc.threads.value <= std::numeric_limits<int>::max()) {
            const auto n = static_cast<int>(*pc.threads.value);
            return n == 0 ? detail::physicalCoresInAffinity() : n;
        }
    }
    return 0;
}

int DispatchTable::providerNumThreads(config::IndexWidth width) {
    // No Slot lock: a published table is read-only (its `tc` is written before the publish), so a
    // query neither waits for a Swap that is preparing a provider nor can deadlock with one.
    const auto* t = active(width);
    if (t == nullptr) { return 0; }
    if (t->tc.get == nullptr) { return 1; }
    return t->tc.get();
}

int DispatchTable::effectiveNumThreads() {
    if (const auto count = getNumThreads(); count > 0) { return count; }
    for (const auto width : {config::IndexWidth::LP64, config::IndexWidth::ILP64}) {
        if (const auto count = providerNumThreads(width); count > 0) { return count; }
    }
    return std::max(1, detail::physicalCoresInAffinity());
}

detail::SymbolTable* DispatchTable::baselineIfOpen(config::IndexWidth width) const {
    return slot(width).baseline.load(std::memory_order_acquire);
}

std::optional<bool> DispatchTable::nancheck() const {
    const int v = nancheck_.load();
    return v < 0 ? std::nullopt : std::optional<bool>{v != 0};
}

void DispatchTable::applyNancheck(bool on) {
    // As applyNumThreads: record first, then apply under each Slot's lock,
    // which a Swap prepares under, so no provider misses the value.
    nancheck_.store(on ? 1 : 0);
    detail::setAdapterNancheck(on);
    for (const auto width : {config::IndexWidth::LP64, config::IndexWidth::ILP64}) {
        auto& s = slot(width);
        {
            std::scoped_lock lk(s.mtx);
            if (const auto* t = active(width); t != nullptr && t->nancheck_set != nullptr) { t->nancheck_set(on ? 1 : 0); }
        }
        std::scoped_lock lk(s.baseline_mtx);
        if (const auto* b = s.baseline.load(std::memory_order_acquire); b != nullptr && b->nancheck_set != nullptr) {
            b->nancheck_set(on ? 1 : 0);
        }
    }
}

bool DispatchTable::hasProvider(config::IndexWidth width) const { return active(width) != nullptr; }

SlotInfo DispatchTable::slotInfo(config::IndexWidth width) const {
    const auto& s = slot(width);
    std::scoped_lock lk(s.mtx);
    SlotInfo info{};
    info.swap_count = s.swaps.load(std::memory_order_relaxed);
    info.last_failure_status = s.last_failure_status;
    info.last_failure = s.last_failure;
    info.bypasses = s.bypasses;
    const auto* t = active(width);
    if (t == nullptr) { return info; }
    info.active = true;
    info.library_path = t->cfg.lib_path;
    const auto slash = t->cfg.lib_path.find_last_of("/\\");
    info.provider_name = slash == std::string::npos ? t->cfg.lib_path : t->cfg.lib_path.substr(slash + 1);
    if (t->cfg.registered != nullptr) { info.provider_name = t->cfg.registered->name; }
    info.prefix = t->cfg.prefix;
    info.suffix = t->cfg.suffix;
    info.binding_mode = t->binding;
    info.thread_control = t->tc.kind;
    info.thread_control_mode = t->tc.mode;
    info.serving_runtime = t->tc.serving_runtime;
    info.isolation = t->isolation;
    return info;
}

std::vector<std::string_view> DispatchTable::prepareSteps() const {
    std::scoped_lock lk(slots_[0].mtx);
    std::vector<std::string_view> names;
    names.reserve(steps_.size());
    for (const auto& step : steps_) {
        names.push_back(step.name);
    }
    return names;
}

expected<void, Status> DispatchTable::insertPrepareStep(std::string_view after, const detail::PrepareStep& step) {
    if (step.run == nullptr) { return unexpected{Status::InvalidConfig}; }
    // Baseline providers are prepared under their own mutex, so steps_ is
    // written under all four.
    std::scoped_lock lk(slots_[0].mtx, slots_[1].mtx, slots_[0].baseline_mtx, slots_[1].baseline_mtx);
    const auto it = std::ranges::find(steps_, after, &detail::PrepareStep::name);
    if (it == steps_.end()) { return unexpected{Status::InvalidConfig}; }
    steps_.insert(it + 1, step);
    return {};
}

// ---------------------------------------------------------------- Gaps

void* DispatchTable::fillRoutine(SymbolTable& t, DenseRoutine routine, bool at_call, bool* unserved) {
    if (void* fn = fillServed(t, routine); fn != nullptr) { return fn; }

    // A Gap. Everything below is the cold path of a first call.
    const auto width = t.cfg.index_width;
    // Unserved: neither provider serves the routine (ADR 0008).
    const auto missing = [&](const SymbolTable* baseline) -> void* {
        if (!at_call) {
            if (unserved != nullptr) { *unserved = true; }
            return nullptr;
        }
        const detail::MissingRoutine miss{
            .routine = detail::routineName(routine),
            .width = width,
            .active_provider = t.cfg.lib_path,
            .baseline_provider = baseline != nullptr ? std::string_view{baseline->cfg.lib_path} : std::string_view{},
        };
        if (onMissing() == OnMissing::Abort) { detail::abortOnUnserved(miss, detail::UnservedAbort::OnMissingAbort); }
        void* stub = detail::unservedStub(routine, width);
        if (stub == nullptr) { detail::abortOnUnserved(miss, detail::UnservedAbort::NoInfoChannel); }
        // As a Gap: the entry takes the stub once, for good, and the CAS winner
        // logs, so each routine is logged once per Active provider and width.
        void* expected = nullptr;
        auto& entry = t.entries[static_cast<std::size_t>(routine)];
        if (!entry.compare_exchange_strong(expected, stub, std::memory_order_acq_rel, std::memory_order_acquire)) { return expected; }
        detail::logUnserved(miss, detail::UnservedReport::Returned);
        return stub;
    };

    if (t.gap_owner == nullptr) { return missing(nullptr); }
    if (onMissing() == OnMissing::Abort) {
        if (!at_call) { return nullptr; }
        const auto name = baselineName(width);
        detail::abortOnGap(
            {.routine = detail::routineName(routine), .width = width, .active_provider = t.cfg.lib_path, .baseline_provider = name});
    }

    SymbolTable* baseline = baselineTable(width);
    void* fn = nullptr;
    bool through_adapter = false;
    // The Active provider being the baseline leaves nowhere else to look.
    if (baseline != nullptr && !sameProvider(baseline->cfg, t.cfg)) {
        // The baseline's own `lapacke` (or `cblas`) decides, as for the Active provider: its
        // native routine, then a pinned Adapter entry over its Fortran LAPACK.
        if (nativeAllowed(*baseline, routine)) { fn = fillNative(*baseline, routine); }
        if (fn == nullptr && adapterRoute(*baseline, routine)) {
            fn = baselinePinnedEntry(*baseline, t, routine);
            through_adapter = fn != nullptr;
        }
    }
    if (fn == nullptr) { return missing(baseline); }

    // The entry takes the baseline's pointer once, for good. The CAS winner
    // logs, so each routine is logged once per Active provider and width.
    void* expected = nullptr;
    auto& entry = t.entries[static_cast<std::size_t>(routine)];
    if (!entry.compare_exchange_strong(expected, fn, std::memory_order_acq_rel, std::memory_order_acquire)) { return expected; }
    std::string_view via;
    if (through_adapter) { via = onCblasSurface(routine) ? " through the CBLAS Adapter" : " through the LAPACKE Adapter"; }
    log(LogLevel::Warning, about(BLASIUS_LOG_EVENT_GAP_ROUTED, width, t.cfg.lib_path, baseline->cfg.lib_path, detail::routineName(routine)),
        "routine '", detail::routineName(routine), "' (", widthName(width), ") is not provided by the active provider '", t.cfg.lib_path,
        "'; served by the baseline provider '", baseline->cfg.lib_path, "'", via);
    return fn;
}

void* DispatchTable::fillRoutine(SymbolTable& t, FortranRoutine routine) {
    if (void* fn = fillNative(t, routine); fn != nullptr) { return fn; }

    // A Gap, decided as for a C routine above.
    const auto width = t.cfg.index_width;
    auto& entry = detail::entryOf(t, routine);
    detail::MissingRoutine miss{
        .routine = detail::routineName(routine),
        .width = width,
        .active_provider = t.cfg.lib_path,
        .baseline_provider = {},
    };
    const auto unserved = [&]() -> void* {
        if (onMissing() == OnMissing::Abort) { detail::abortOnUnserved(miss, detail::UnservedAbort::OnMissingAbort); }
        void* stub = detail::unservedStub(routine, width);
        if (stub == nullptr) { detail::abortOnUnserved(miss, detail::UnservedAbort::NoInfoChannel); }
        if (fortranUnserved() == config::fortran_unserved::abort) {
            detail::abortOnUnserved(miss, detail::UnservedAbort::FortranUnservedAbort);
        }
        void* expected = nullptr;
        if (!entry.compare_exchange_strong(expected, stub, std::memory_order_acq_rel, std::memory_order_acquire)) { return expected; }
        detail::logUnserved(miss, detail::UnservedReport::InfoArgument);
        return stub;
    };

    if (t.gap_owner == nullptr) { return unserved(); }
    if (onMissing() == OnMissing::Abort) {
        const auto name = baselineName(width);
        miss.baseline_provider = name;
        detail::abortOnGap(miss);
    }
    SymbolTable* baseline = baselineTable(width);
    void* fn = baseline != nullptr && !sameProvider(baseline->cfg, t.cfg) ? fillNative(*baseline, routine) : nullptr;
    if (baseline != nullptr) { miss.baseline_provider = baseline->cfg.lib_path; }
    if (fn == nullptr) { return unserved(); }

    void* expected = nullptr;
    if (!entry.compare_exchange_strong(expected, fn, std::memory_order_acq_rel, std::memory_order_acquire)) { return expected; }
    log(LogLevel::Warning, about(BLASIUS_LOG_EVENT_GAP_ROUTED, width, t.cfg.lib_path, baseline->cfg.lib_path, miss.routine),
        "Fortran routine '", miss.routine, "' (", widthName(width), ") is not provided by the active provider '", t.cfg.lib_path,
        "'; served by the baseline provider '", baseline->cfg.lib_path, "'");
    return fn;
}

DispatchTable::BaselinePlan DispatchTable::baselinePlan(config::IndexWidth width, bool with_override) {
    BaselinePlan plan;
    if (const auto source = with_override ? baseline_source_ : nullptr; source != nullptr) {
        plan.floor = source(width);
        return plan;
    }
    // The Slot's resolved `baseline=` (resolving the Slot if this is its first use).
    const auto sc = resolver_.resolve(config::surface::dense, detail::resolverWidth(width));
    if (!sc.baseline.from_default_search) {
        // Discovery, never the `preload` source: a Baseline provider is not
        // taken from a preload.
        plan.configured = providers::candidatesFor(sc.baseline, width, discovery_.platform, discoveryContext());
        plan.configured_text = sc.baseline.stated.to_string() + "' (" + describeSource(sc.baseline.prov) + ")";
        plan.configured_text.insert(0, "'");
    }
    plan.floor = providers::baselineCandidates(width);
    return plan;
}

SymbolTable* DispatchTable::baselineTable(config::IndexWidth width) {
    auto& s = slot(width);
    if (auto* b = s.baseline.load(std::memory_order_acquire); b != nullptr) { return b; }
    std::scoped_lock lk(s.baseline_mtx);
    if (auto* b = s.baseline.load(std::memory_order_acquire); b != nullptr) { return b; }

    const auto open = [&](const std::vector<config::ProviderConfig>& candidates) -> SymbolTable* {
        for (const auto& candidate : candidates) {
            if (candidate.lib_path.empty()) { continue; }
            auto fresh = std::make_unique<SymbolTable>();
            fresh->cfg = candidate;
            fresh->cfg.index_width = width; // a baseline never serves the other width
            // The same prepare path as a Swap, so the requested thread count is
            // applied before the first call. Not published to any Slot.
            if (!prepare(*fresh, true, true)) { continue; }
            log(LogLevel::Info, about(BLASIUS_LOG_EVENT_PROVIDER_OPENED, width, {}, fresh->cfg.lib_path), "opened baseline provider '",
                fresh->cfg.lib_path, "' (", widthName(width), ") for Gaps");
            s.baseline_owner = std::move(fresh);
            s.baseline.store(s.baseline_owner.get(), std::memory_order_release);
            // Threads that already re-applied must do it again for a Baseline provider that is OpenMP-served.
            detail::bumpThreadGeneration();
            return s.baseline_owner.get();
        }
        return nullptr;
    };

    const auto plan = baselinePlan(width);
    if (!plan.configured_text.empty()) {
        if (auto* b = open(plan.configured); b != nullptr) { return b; }
        log(LogLevel::Warning, about(BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE, width), "baseline ", plan.configured_text, " for ",
            widthName(width), " could not be loaded; the Shipped baseline serves Gaps instead");
    }
    return open(plan.floor);
}

std::string DispatchTable::baselinePath(config::IndexWidth width) const {
    const auto* b = slot(width).baseline.load(std::memory_order_acquire);
    return b != nullptr ? b->cfg.lib_path : std::string{};
}

std::string DispatchTable::baselineName(config::IndexWidth width) {
    auto& s = slot(width);
    std::scoped_lock lk(s.baseline_mtx);
    if (const auto* b = s.baseline.load(std::memory_order_acquire); b != nullptr) { return b->cfg.lib_path; }
    const auto plan = baselinePlan(width);
    for (const auto* list : {&plan.configured, &plan.floor}) {
        for (const auto& candidate : *list) {
            if (!candidate.lib_path.empty()) { return candidate.lib_path; }
        }
    }
    return {};
}

void DispatchTable::applyThreadsToBaseline(config::IndexWidth width, int num_threads) {
    auto& s = slot(width);
    std::scoped_lock lk(s.baseline_mtx);
    const auto* b = s.baseline.load(std::memory_order_acquire);
    if (b == nullptr) { return; }
    detail::applyProcessWide(b->tc, num_threads);
    detail::applyOnThisThread(b->tc, num_threads);
}

void DispatchTable::setBaselineSource(BaselineSource source) {
    std::scoped_lock lk(slots_[0].baseline_mtx, slots_[1].baseline_mtx);
    baseline_source_ = source;

    for (auto& s : slots_) {
        // Retired, never freed: entries already filled from it still call it.
        s.baseline.store(nullptr, std::memory_order_release);
        if (s.baseline_owner != nullptr) { s.baseline_retired.push_back(std::move(s.baseline_owner)); }
    }
}

RoutineRoute DispatchTable::probeRoute(SymbolTable& t, DenseRoutine routine, SymbolTable*& baseline, bool& baseline_tried) {
    RoutineRoute route{.routine = detail::routineName(routine), .route = Route::Unserved, .provider = {}};
    // Read-only probes: no table entry is filled, so a report changes nothing.
    if (nativeAllowed(t, routine) && lookupSymbol(t, mangleSymbol(route.routine, t.cfg)) != nullptr) {
        route.route = Route::Native;
        route.provider = t.cfg.lib_path;
        return route;
    }
    if (adapterRoute(t, routine)) {
        route.route = Route::Adapter;
        route.provider = t.cfg.lib_path;
        return route;
    }
    if (!baseline_tried) {
        baseline = baselineTable(t.cfg.index_width);
        baseline_tried = true;
    }
    if (baseline != nullptr && !sameProvider(baseline->cfg, t.cfg)) {
        if (nativeAllowed(*baseline, routine) && lookupSymbol(*baseline, mangleSymbol(route.routine, baseline->cfg)) != nullptr) {
            route.route = Route::GapBaseline;
            route.provider = baseline->cfg.lib_path;
        } else if (adapterRoute(*baseline, routine)) {
            // Whether the pool has a slot is not probed: a report assigns none.
            route.route = Route::BaselineAdapter;
            route.provider = baseline->cfg.lib_path;
        }
    }
    return route;
}

CoverageReport DispatchTable::coverage(Surface surface, config::IndexWidth width) { return coverageOf(surface, width); }

CoverageReport DispatchTable::coverage(config::IndexWidth width) { return coverageOf(std::nullopt, width); }

CoverageReport DispatchTable::coverageOf(std::optional<Surface> surface, config::IndexWidth width) {
    CoverageReport report{.surface = surface.value_or(Surface::Cblas), .width = width};
    std::scoped_lock lk(slot(width).mtx); // never during a Swap on this width
    auto* t = active(width);
    if (t == nullptr) { return report; }
    report.active = true;
    report.active_provider = t->cfg.lib_path;

    SymbolTable* baseline = nullptr;
    bool baseline_tried = false;
    for (std::size_t i = 0; i < detail::kDenseRoutineCount; ++i) {
        const auto routine = static_cast<DenseRoutine>(i);
        if ((surface && onCblasSurface(routine) != (*surface == Surface::Cblas)) || detail::servedByBlasius(routine)) { continue; }
        ++report.routine_count;
        auto route = probeRoute(*t, routine, baseline, baseline_tried);
        if (route.route == Route::Native) {
            ++report.native_count;
        } else if (route.route == Route::Adapter) {
            ++report.adapter_count;
        } else {
            report.gaps.push_back(std::move(route));
        }
    }
    if (baseline != nullptr) { report.baseline_provider = baseline->cfg.lib_path; }
    return report;
}

std::optional<RoutineRoute> DispatchTable::routeOf(std::string_view base_name, config::IndexWidth width) {
    const auto routine = detail::findDenseRoutine(base_name);
    if (!routine || detail::servedByBlasius(*routine)) { return std::nullopt; }
    std::scoped_lock lk(slot(width).mtx);
    auto* t = active(width);
    if (t == nullptr) { return RoutineRoute{.routine = std::string{base_name}, .route = Route::Unserved, .provider = {}}; }
    SymbolTable* baseline = nullptr;
    bool baseline_tried = false;
    return probeRoute(*t, *routine, baseline, baseline_tried);
}

void DispatchTable::reset() {
    std::scoped_lock lk(slots_[0].mtx, slots_[1].mtx);
    for (auto& p : active_.dense) {
        p.store(nullptr, std::memory_order_release);
    }
    requested_threads_.store(kNoThreadRequest);
}

} // namespace blasius
