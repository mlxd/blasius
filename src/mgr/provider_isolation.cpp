// SPDX-License-Identifier: Apache-2.0
/**
 * @file provider_isolation.cpp
 * @brief Provider isolation steps of Swap prepare.
 *
 * See provider_isolation.hpp.
 */

#include "provider_isolation.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <span>
#include <string>

#include "logging.hpp"
#include "preload_source.hpp"
#include "symbol_modifer.hpp"

#ifndef _WIN32
#include <dlfcn.h>
#endif
#ifdef __APPLE__
#include "macho_images.hpp"
#endif

namespace blasius::detail {

namespace {

std::atomic<bool> g_rebind_enabled{true};
std::atomic<bool> g_rebind_unsupported{false};

using Clock = std::chrono::steady_clock;

std::uint64_t since(Clock::time_point start) {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
}

const char* widthName(config::IndexWidth w) { return w == config::IndexWidth::ILP64 ? "ilp64" : "lp64"; }

std::atomic<bool> g_runtime_check_enabled{true};

/**
 * @brief A refusal is a Warning, except for a Best-available search candidate, which `auto` skips
 *        with an Info (ADR 0007).
 */
LogLevel refusalLevel(const PrepareContext& ctx) { return ctx.best_available ? LogLevel::Info : LogLevel::Warning; }

/**
 * @brief Another LLVM-family runtime object that serves a provider this table has prepared, as a phrase for a
 *        refusal; empty when there is none. The caller holds `ctx.prepared.mtx`.
 * @param ctx The prepare in progress.
 * @param base The mapped base of the runtime the incoming provider would use; null for one not mapped yet.
 */
std::string servingConflict(const PrepareContext& ctx, const void* base) {
    for (const auto& p : ctx.prepared.entries) {
        const auto& other = p.table->llvm_runtime;
        if (p.table != &ctx.incoming && other.base != nullptr && other.base != base) {
            return "'" + other.path + "', which serves '" + p.table->cfg.lib_path + "'";
        }
    }
    return {};
}

/**
 * @brief A different LLVM-family runtime object that has started in this process, as a phrase for a
 *        refusal; empty when none has.
 * @param runtimes The LLVM-family objects mapped now.
 * @param base The mapped base of the runtime the incoming provider would use; null for one not mapped yet.
 */
std::string startedConflict(const std::vector<isolation::LlvmRuntimeObject>& runtimes, const void* base) {
    if (const auto started = isolation::started_llvm_runtime(runtimes); started && started->base != base) {
        return "'" + started->path + "', which has started in this process";
    }
    return {};
}

/** @brief Whether two providers would be found under the same exported names (the same library and Symbol mangling). */
bool sameNames(const config::ProviderConfig& a, const config::ProviderConfig& b) {
    return mangleSymbol("cblas_dgemm", a) == mangleSymbol("cblas_dgemm", b) &&
        mangleFortranSymbol("dgemm", a) == mangleFortranSymbol("dgemm", b);
}

#ifndef _WIN32
/** @brief Whether the provider image is a flat-namespace Mach-O (macOS); false elsewhere. */
bool flatNamespace([[maybe_unused]] void* handle) {
#ifdef __APPLE__
    const auto image = isolation::image_of_handle(handle);
    return image && (image->header->flags & MH_TWOLEVEL) == 0;
#else
    return false;
#endif
}
#endif

/**
 * @brief Prepare step: run the provider's prime hook, before rebinding (ADR 0001).
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or why the Swap stops with the old provider kept.
 */
Outcome stepPrime(PrepareContext& ctx) {
    auto& t = ctx.incoming;
    // A static link already resolved everything the provider needs (ADR 0003).
    if (t.cfg.prime == presets::PrimeHook::None || t.binding == BindingMode::StaticLink) { return {}; }
    const auto start = Clock::now();
    // One length-1 cblas_ddot at the provider's own width. For MKL one prime
    // maps every lazily loaded layer, covering both widths and every
    // threading layer.
    const auto name = mangleSymbol("cblas_ddot", t.cfg);
    void* fn = providerSymbol(t, name.c_str());
    if (fn == nullptr) {
        std::string why = "prime hook needs '" + name + "'";
        return fail(Status::SymbolNotFound, std::move(why));
    }
    const double x = 1.0;
    const double y = 1.0;
    if (ctx.width == config::IndexWidth::ILP64) {
        using Ddot64 = double(long long, const double*, long long, const double*, long long);
        (void)reinterpret_cast<Ddot64*>(fn)(1, &x, 1, &y, 1);
    } else {
        using Ddot32 = double(int, const double*, int, const double*, int);
        (void)reinterpret_cast<Ddot32*>(fn)(1, &x, 1, &y, 1);
    }
    t.isolation.primed = true;
    t.isolation.prime_ns = since(start);
    return {};
}

/**
 * @brief Prepare step: rebind the provider's own references to its own definitions, so no other object captures them (Linux ELF; ADR 0001).
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or why the Swap stops with the old provider kept.
 */
Outcome stepRebind(PrepareContext& ctx) {
    auto& t = ctx.incoming;
#ifdef __linux__
    // A static link already bound the provider's internals to its own
    // definitions, and --exclude-libs keeps them out of global scope (ADR 0003).
    if (!g_rebind_enabled.load(std::memory_order_relaxed) || t.binding == BindingMode::StaticLink) { return {}; }
    const auto start = Clock::now();
    // The owned set is what BLASius can prove is the provider's: its DT_NEEDED
    // closure and the layers the preset names (else, for a runtime load, the new objects in its
    // own directory), each held open while it is read and rewritten.
    isolation::OwnedObjects pinned;
    // A preload under the `preload` source is adopted like a dynamic link.
    const bool adopted = t.binding == BindingMode::DynamicLink || t.binding == BindingMode::Preload;
    auto st = adopted ? isolation::dependency_objects(t.loader.handle(), t.cfg.layers, pinned)
                      : isolation::owned_objects(t.mapped_before, t.loader.handle(), t.cfg.layers, pinned);
    const std::span<link_map* const> owned = pinned.objects();
    if (g_rebind_unsupported.load(std::memory_order_relaxed)) { st = isolation::RebindStatus::Unsupported; }
    if (st == isolation::RebindStatus::Unsupported) {
        // Not an ELF platform rebinding handles. While an unprefixed provider
        // is preloaded, a second unprefixed provider loaded by path would bind
        // its own calls to the preload: refuse it (ADR 0001,
        // ADR 0002).
        if (t.binding == BindingMode::RuntimeLoad && t.cfg.prefix.empty() && unprefixedProviderPreloaded()) {
            std::string why = "an unprefixed provider is preloaded and rebinding is unavailable here, so '" + t.cfg.lib_path +
                "' would bind its own calls to the preload";
            log(refusalLevel(ctx),
                {
                    .event = BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE,
                    .slot = denseSlot(ctx.width == config::IndexWidth::ILP64),
                    .provider = t.cfg.lib_path,
                },
                "refusing '", t.cfg.lib_path, "' at ", widthName(ctx.width), ": ", why);
            return fail(Status::IsolationFailed, std::move(why));
        }
        return {};
    }

    if (adopted && st == isolation::RebindStatus::Ok) {
        // Loaded elsewhere first: its exports may already be in global scope
        // next to another definition of the same names. Scanned before
        // rebinding, so a provider `auto` skips is left as it was found.
        isolation::CollisionReport report;
        if (isolation::scan_collisions(owned, report) == isolation::RebindStatus::Ok && report.names > 0) {
            t.isolation.collisions = report.names;
            t.isolation.collisions_expected = !owned.empty() && isolation::needed_by_other(owned.front(), owned);
            std::string note = std::to_string(report.names) + " exported name(s) also defined by";
            for (const auto& o : report.objects) {
                note += " '" + o + "'";
            }
            note += " (e.g.";
            for (const auto& e : report.examples) {
                note += " " + e;
            }
            note += ')';
            t.isolation.collision_note = note;
            if (ctx.best_available && t.binding != BindingMode::Preload) {
                // A named provider in this state only warns; `auto` skips it,
                // so the search moves on to its next
                // word. A preload is first in global scope by design, so what
                // else defines its names is expected, under `auto` too.
                std::string why = "loaded before BLASius opened it, and " + note;
                return fail(Status::IsolationFailed, std::move(why));
            }
            const bool named = !t.cfg.provider.empty();
            // A preload is first in global scope by design: what else defines
            // its names is expected, and is logged at Info.
            const auto level =
                (named && !t.isolation.collisions_expected && t.binding != BindingMode::Preload) ? LogLevel::Warning : LogLevel::Info;
            log(level,
                {
                    .event = BLASIUS_LOG_EVENT_PROVIDER_OPENED,
                    .slot = denseSlot(ctx.width == config::IndexWidth::ILP64),
                    .provider = t.cfg.lib_path,
                },
                "provider '", t.cfg.lib_path, "' was loaded before BLASius opened it",
                t.isolation.collisions_expected ? " (a Consumer's dependency)" : "", "; ", note, "; using it anyway");
        }
    }

    isolation::RebindResult result{.status = st, .counts = {}};
    if (st == isolation::RebindStatus::Ok) { result = isolation::rebind(owned); }
    if (result.status != isolation::RebindStatus::Ok) {
        std::string why = std::string{"rebinding: "} + isolation::to_string(result.status);
        return fail(Status::IsolationFailed, std::move(why));
    }
    t.isolation.rebound = true;
    t.isolation.owned_objects = result.counts.objects;
    t.isolation.rebound_slots = result.counts.rebound_functions + result.counts.rebound_data;
    t.isolation.rebind_ns = since(start);
#else
    (void)t;
#endif
    return {};
}

/**
 * @brief Prepare step: run the provider's init hook, after rebinding (ADR 0001).
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or why the Swap stops with the old provider kept.
 */
Outcome stepInit(PrepareContext& ctx) {
    auto& t = ctx.incoming;
    if (t.cfg.init == presets::InitHook::None) { return {}; }
    const auto start = Clock::now();
    // OpenBLAS's own gotoblas_init returns at once when it already ran, so a
    // constructor that did initialise its own copy is not repeated. Some
    // builds leak the plain name (scipy-openblas); renamed ones mangle it.
    void* fn = nullptr;
    for (const auto& name : {std::string{"gotoblas_init"}, mangleSymbol("gotoblas_init", t.cfg)}) {
        fn = providerSymbol(t, name.c_str());
        if (fn != nullptr) { break; }
    }
    if (fn == nullptr) {
        log(LogLevel::Debug,
            {
                .event = BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE,
                .slot = denseSlot(ctx.width == config::IndexWidth::ILP64),
                .provider = t.cfg.lib_path,
            },
            "provider '", t.cfg.lib_path, "' has no gotoblas_init; init hook skipped");
        return {};
    }
    reinterpret_cast<void (*)()>(fn)();
    t.isolation.initialised = true;
    t.isolation.init_ns = since(start);
    return {};
}

#ifndef _WIN32
/** @brief The parallel-region entry that tells a runtime of `family` is in scope. */
const char* forkEntry(presets::OpenMpFamily family) { return family == presets::OpenMpFamily::Gnu ? "GOMP_parallel" : "__kmpc_fork_call"; }

const char* familyName(presets::OpenMpFamily family) {
    switch (family) {
        case presets::OpenMpFamily::Gnu: return "gnu";
        case presets::OpenMpFamily::Llvm: return "llvm";
        case presets::OpenMpFamily::Intel: return "intel";
        case presets::OpenMpFamily::None: break;
    }
    return "none";
}

/**
 * @brief The file names a runtime of `family` goes by on this platform, most specific first.
 * @details macOS has no `libgomp`: an ArmPL there carries LLVM `libomp`.
 */
std::vector<std::string_view> runtimeFiles(presets::OpenMpFamily family) {
#ifdef __APPLE__
    switch (family) {
        case presets::OpenMpFamily::Llvm: return {"libomp.dylib"};
        case presets::OpenMpFamily::Intel: return {"libiomp5.dylib"};
        default: return {};
    }
#else
    switch (family) {
        case presets::OpenMpFamily::Gnu: return {"libgomp.so.1"};
        case presets::OpenMpFamily::Llvm: return {"libomp.so.5", "libomp.so"};
        case presets::OpenMpFamily::Intel: return {"libiomp5.so"};
        default: return {};
    }
#endif
}

/** @brief Where the object that defines `entry` in `handle`'s scope is mapped; null when it defines none. */
const void* definingBase(void* handle, const char* entry) {
    void* fn = dlsym(handle, entry);
    Dl_info info{};
    return fn != nullptr && dladdr(fn, &info) != 0 ? info.dli_fbase : nullptr;
}
#endif

/**
 * @brief Swap an `_mp` provider for its serial file, with a Warning, where its preset allows it (macOS ArmPL).
 * @param ctx The prepare in progress; its provider's `lib_path` becomes the serial file.
 * @param why What went wrong with the threaded file.
 * @return Whether there was a serial file to fall back to.
 */
bool fallBackToSerial(PrepareContext& ctx, const std::string& why) {
    auto& c = ctx.incoming.cfg;
    if (!c.preload_runtime || c.serial_fallback.empty()) { return false; }
    log(LogLevel::Warning,
        {
            .event = BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE,
            .slot = denseSlot(ctx.width == config::IndexWidth::ILP64),
            .provider = c.lib_path,
        },
        "provider '", c.lib_path, "' cannot be used here (", why, "); serving the serial file '", c.serial_fallback,
        "' instead, as threading=serial would");
    c.lib_path = std::move(c.serial_fallback);
    c.serial_fallback.clear();
    c.preload_runtime = false;
    return true;
}

} // namespace

/**
 * @brief Prepare step: refuse the same provider at the other width when both widths' objects export the same names.
 *
 * The OpenMP runtime rule needs the provider mapped, so it is its own step (stepRefuseRuntime).
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or why the Swap stops with the old provider kept.
 */
Outcome stepRefuseConflicts(PrepareContext& ctx) {
    const auto& cfg = ctx.incoming.cfg;
    std::scoped_lock lk(ctx.prepared.mtx);

    for (const auto& p : ctx.prepared.entries) {
        const auto& other = p.table->cfg;
        // The same provider in both widths, both widths' objects exporting the
        // same names: the second load's constructors would run against the
        // first copy, which no hook repairs. One object
        // serving both widths under distinct names (MKL _64) passes.
        if (p.width != ctx.width && !cfg.provider.empty() && other.provider == cfg.provider &&
            (cfg.same_names_both_widths || other.same_names_both_widths) && sameNames(cfg, other)) {
            std::string why = "'" + cfg.provider + "' is already prepared at " + widthName(p.width) + " from '" + other.lib_path +
                "' under the same names";
            log(refusalLevel(ctx),
                {
                    .event = BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE,
                    .slot = denseSlot(ctx.width == config::IndexWidth::ILP64),
                    .provider = cfg.lib_path,
                },
                "refusing '", cfg.lib_path, "' at ", widthName(ctx.width), ": ", why);
            return fail(Status::RefusedSameNamesBothWidths, std::move(why));
        }
    }

    // Reserve: a concurrent Swap on the other width now sees this provider.
    // swapLocked drops the reservation if a later step fails.
    ctx.prepared.entries.push_back({.table = &ctx.incoming, .width = ctx.width});
    return {};
}

/**
 * @brief Prepare step: at most one LLVM-family OpenMP runtime object serves providers.
 *
 * LLVM `libomp` and Intel `libiomp5` share the `__kmpc_*` ABI, and two distinct objects that both
 * start abort with `OMP: Error #15` (or run into undefined behaviour under `KMP_DUPLICATE_LIB_OK`,
 * which this check ignores). It runs after `detect_thread_control`, because that is where the
 * object that serves the provider is measured: the provider's own `__kmpc_fork_call` or
 * `GOMP_parallel` bound global scope first, named by `dladdr`. Nothing here asks a runtime
 * anything, since any `omp_*` query would start it. The step runs before `apply_thread_count`, the
 * first call that can.
 *
 * The incoming provider is refused when its serving runtime is an LLVM-family object (one that
 * defines `__kmpc_fork_call`) and a different one either serves a provider this table has
 * prepared (Active or retained), or has started in the process (a Consumer's own, say: see
 * isolation::started_llvm_runtime). Load-order capture is accepted: a provider whose `__kmpc_*`
 * bound to another provider's runtime is served by it, and one runtime serving both is no
 * conflict. A runtime that is mapped and never serves anything is not either, and `libgomp` beside
 * one LLVM-family runtime is fine.
 *
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or RefusedOpenMpFamily with both runtime objects in the failure detail.
 */
Outcome stepRefuseRuntime(PrepareContext& ctx) {
    auto& t = ctx.incoming;
    if (!g_runtime_check_enabled.load(std::memory_order_relaxed) || t.tc.serving_base == nullptr) { return {}; }
    const auto runtimes = isolation::mapped_llvm_runtimes();
    const auto mine = std::ranges::find(runtimes, t.tc.serving_base, &isolation::LlvmRuntimeObject::base);
    if (mine == runtimes.end()) { return {}; } // libgomp, or any runtime outside the LLVM family

    std::string with;
    {
        // Record this provider's runtime and compare with the others under one lock, so two
        // concurrent Swaps (one per width) cannot both pass.
        std::scoped_lock lk(ctx.prepared.mtx);
        t.llvm_runtime = *mine;
        with = servingConflict(ctx, mine->base);
        if (!with.empty()) { t.llvm_runtime = {}; }
    }
    if (with.empty()) { with = startedConflict(runtimes, mine->base); }
    if (with.empty()) { return {}; }

    std::string why = "its OpenMP runtime '" + mine->path + "' cannot share the process with " + with +
        ": one LLVM-family runtime serves providers (a second aborts with 'OMP: Error #15')";
    log(refusalLevel(ctx),
        {
            .event = BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE,
            .slot = denseSlot(ctx.width == config::IndexWidth::ILP64),
            .provider = t.cfg.lib_path,
        },
        "refusing '", t.cfg.lib_path, "': ", why);
    return fail(Status::RefusedOpenMpFamily, std::move(why));
}

/**
 * @brief Prepare step: preload the OpenMP runtime a threaded provider file leaves undefined, before the file is
 *        opened.
 *
 * ArmPL's `_mp` file has undefined `GOMP_*` (or `__kmpc_*`) and no DT_NEEDED on a runtime
 * so it loads only where a runtime is already in global scope. The preset says
 * which file that is (`preload_runtime`); this step opens the runtime the preset's `openmp_family`
 * names with `RTLD_GLOBAL`, so the `_mp` file's references bind to it at `dlopen`. It never loads a
 * different runtime to unify with another one. The candidates, in order: the file the provider's own
 * directory ships under the family's name (macOS: the bundled `libomp.dylib`, by absolute path), then
 * (Linux) the same name through the loader's search. A family whose parallel-region entry is already
 * in global scope needs no preload: the file binds to what the process has.
 *
 * An LLVM-family runtime falls under the one-runtime rule: the preload is refused,
 * before anything is mapped, when a different LLVM-family object serves a provider this table has
 * prepared or has started in the process. An object that is already mapped and is that one is no
 * conflict. A preload that cannot be had (refused, or no runtime found) fails the Swap with the old
 * provider kept, or, where the preset allows (`serial_fallback`, macOS), serves the serial file with a
 * Warning. `threading=serial` never gets here: its candidate has `preload_runtime` unset.
 *
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or RefusedOpenMpFamily or LibraryNotFound with the old provider kept.
 */
Outcome stepPreloadRuntime(PrepareContext& ctx) {
#ifdef _WIN32
    (void)ctx;
    return {};
#else
    const auto& c = ctx.incoming.cfg;
    const auto family = c.openmp_family.value_or(presets::OpenMpFamily::None);
    if (!c.preload_runtime || c.registered != nullptr || c.preloaded || family == presets::OpenMpFamily::None) { return {}; }

    const auto refuse = [&ctx, &c](Status status, std::string why, LogLevel level) -> Outcome {
        if (fallBackToSerial(ctx, why)) { return {}; }
        log(level,
            {
                .event = BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE,
                .slot = denseSlot(ctx.width == config::IndexWidth::ILP64),
                .provider = c.lib_path,
            },
            "refusing '", c.lib_path, "' at ", widthName(ctx.width), ": ", why);
        return fail(status, std::move(why));
    };

    const char* entry = forkEntry(family);
    if (dlsym(RTLD_DEFAULT, entry) != nullptr) {
        log(LogLevel::Debug, {.event = BLASIUS_LOG_EVENT_PROVIDER_OPENED, .provider = c.lib_path}, "provider '", c.lib_path,
            "' needs no OpenMP preload: ", entry, " is already in global scope");
        return {};
    }

    std::vector<std::string> candidates;
    if (const auto dir = std::filesystem::path{c.lib_path}.parent_path(); !dir.empty()) {
        for (const auto name : runtimeFiles(family)) {
            std::error_code ec;
            if (const auto bundled = dir / name; std::filesystem::exists(bundled, ec)) { candidates.push_back(bundled.string()); }
        }
    }
#ifndef __APPLE__
    // The system's: a leaf name goes through the loader's search, which on macOS includes the current directory.
    for (const auto name : runtimeFiles(family)) {
        candidates.emplace_back(name);
    }
#endif

    const bool llvm_family = family != presets::OpenMpFamily::Gnu;
    const bool check = llvm_family && g_runtime_check_enabled.load(std::memory_order_relaxed);
    const auto mapped = check ? isolation::mapped_llvm_runtimes() : std::vector<isolation::LlvmRuntimeObject>{};
    std::string tried;
    for (const auto& candidate : candidates) {
        // Mapped already (the Consumer's, or an idle copy)? NOLOAD maps nothing.
        // NOLINTNEXTLINE(bugprone-signed-bitwise): dlopen's flags are an int bit set by POSIX
        void* mapped_already = dlopen(candidate.c_str(), RTLD_LAZY | RTLD_NOLOAD);
        if (check) {
            // Before anything is mapped: another LLVM-family object serving or started is refused.
            const void* base = mapped_already != nullptr ? definingBase(mapped_already, entry) : nullptr;
            std::string with;
            {
                std::scoped_lock lk(ctx.prepared.mtx);
                with = servingConflict(ctx, base);
            }
            if (with.empty()) { with = startedConflict(mapped, base); }
            if (!with.empty()) {
                std::string detail = "its OpenMP runtime '";
                detail += candidate;
                detail += "' (preloaded for the ";
                detail += familyName(family);
                detail += " family) cannot share the process with ";
                detail += with;
                detail += ": one LLVM-family runtime serves providers (a second aborts with 'OMP: Error #15')";
                return refuse(Status::RefusedOpenMpFamily, std::move(detail), refusalLevel(ctx));
            }
        }
        // NOLINTNEXTLINE(bugprone-signed-bitwise): dlopen's flags are an int bit set by POSIX
        const int flags = RTLD_NOW | RTLD_GLOBAL | RTLD_NODELETE | (mapped_already != nullptr ? RTLD_NOLOAD : 0);
        if (dlopen(candidate.c_str(), flags) != nullptr) {
            log(LogLevel::Info, {.event = BLASIUS_LOG_EVENT_PROVIDER_OPENED, .provider = c.lib_path}, "preloaded the ", familyName(family),
                " OpenMP runtime '", candidate, "' (RTLD_GLOBAL) for '", c.lib_path, "'");
            return {};
        }
        const char* err = dlerror(); // NOLINT(concurrency-mt-unsafe): glibc keeps the dlerror state per thread
        tried += (tried.empty() ? "" : "; ") + candidate + ": " + (err != nullptr ? err : "dlopen failed");
    }
    return refuse(Status::LibraryNotFound,
                  std::string{"no "} + familyName(family) + " OpenMP runtime could be preloaded for '" + c.lib_path + "' (" +
                      (tried.empty() ? std::string{"none found"} : tried) + ")",
                  LogLevel::Info);
#endif
}

/**
 * @brief Open the provider with isolation's flags, or adopt the copy already mapped (Binding mode dynamic link).
 * @param ctx The prepare in progress (the incoming provider's table).
 * @return Ok, or why the Swap stops with the old provider kept.
 */
Outcome openProvider(PrepareContext& ctx) {
    auto& t = ctx.incoming;
    const auto start = Clock::now();
    if (t.cfg.registered != nullptr) {
        // Static link: the registering object is already mapped and pinned,
        // and the table holds every address (ADR 0003). Nothing to open.
        t.binding = BindingMode::StaticLink;
        t.isolation.open_ns = since(start);
        return {};
    }
#ifdef _WIN32
    if (t.loader.loadLibrary(t.cfg.lib_path.c_str()) == nullptr) {
        std::string why = t.loader.lastError();
        return fail(Status::LibraryNotFound, std::move(why));
    }
#else
    // The snapshot comes first. Rebinding owns only objects new since it,
    // and, when the preset names no layers, the new objects in the
    // provider's own directory are its layers.
    t.mapped_before = isolation::LoadedObjects::capture();
    constexpr int kFlags = RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE;
    // NOLINTNEXTLINE(bugprone-signed-bitwise): dlopen's flags are an int bit set by POSIX
    void* handle = dlopen(t.cfg.lib_path.c_str(), kFlags | RTLD_NOLOAD);
    if (t.cfg.preloaded) {
        // The `preload` source adopts the object the process preloaded and
        // never maps one itself.
        if (handle == nullptr) {
            std::string why = "preloaded '" + t.cfg.lib_path + "' is no longer mapped";
            return fail(Status::LibraryNotFound, std::move(why));
        }
        t.binding = BindingMode::Preload;
    } else if (handle != nullptr) {
        // Mapped before BLASius opened it (ADR 0003): adopt it. The NOLOAD
        // open with RTLD_NODELETE also pins it. Unless BLASius mapped it
        // itself for another table (MKL's one object serving both widths):
        // that is still a runtime load, already rebound, and the snapshot
        // leaves nothing new to rebind.
        bool ours = false;
        {
            std::scoped_lock lk(ctx.prepared.mtx);
            for (const auto& p : ctx.prepared.entries) {
                ours = ours || (p.table != &t && p.handle == handle);
            }
        }
        if (!ours) { t.binding = BindingMode::DynamicLink; }
    } else {
        handle = dlopen(t.cfg.lib_path.c_str(), kFlags);
    }
    if (handle == nullptr && t.cfg.preload_runtime && !t.cfg.serial_fallback.empty()) {
        // The threaded file will not open even with its runtime preloaded (macOS: its @rpath/libomp.dylib
        // does not resolve): the serial file, with a Warning.
        const char* err = dlerror(); // NOLINT(concurrency-mt-unsafe): glibc keeps the dlerror state per thread
        if (fallBackToSerial(ctx, err != nullptr ? err : "dlopen failed")) { handle = dlopen(t.cfg.lib_path.c_str(), kFlags); }
    }
    if (handle == nullptr) {
        const char* err = dlerror(); // NOLINT(concurrency-mt-unsafe): glibc keeps the dlerror state per thread
        std::string why = err != nullptr ? err : "dlopen failed";
        log(LogLevel::Info,
            {
                .event = BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE,
                .slot = denseSlot(ctx.width == config::IndexWidth::ILP64),
                .provider = t.cfg.lib_path,
            },
            "could not open provider '", t.cfg.lib_path, "': ", why);
        return fail(Status::LibraryNotFound, std::move(why));
    }
    t.loader.adopt(handle);
    {
        std::scoped_lock lk(ctx.prepared.mtx);
        for (auto& p : ctx.prepared.entries) {
            if (p.table == &t) { p.handle = handle; }
        }
    }
    if (flatNamespace(handle)) {
        t.isolation.platform_note = "flat-namespace image: its references are not isolated";
        log(LogLevel::Warning,
            {
                .event = BLASIUS_LOG_EVENT_PROVIDER_OPENED,
                .slot = denseSlot(ctx.width == config::IndexWidth::ILP64),
                .provider = t.cfg.lib_path,
            },
            "provider '", t.cfg.lib_path, "' is a flat-namespace image; BLASius cannot isolate it");
    }
#endif
    t.isolation.open_ns = since(start);
    return {};
}

void installIsolationSteps(DispatchTable& table) {
    // Each runs once per provider: a Swap back to a retained provider finds it
    // already primed, rebound and initialised.
    (void)table.insertPrepareStep("open", {.name = "prime", .every_swap = false, .run = &stepPrime});
    (void)table.insertPrepareStep("prime", {.name = "rebind", .every_swap = false, .run = &stepRebind});
    (void)table.insertPrepareStep("rebind", {.name = "init", .every_swap = false, .run = &stepInit});
    // Before the file is opened: the OpenMP runtime a threaded file leaves undefined.
    (void)table.insertPrepareStep("refuse_conflicts", {.name = "preload_runtime", .every_swap = false, .run = &stepPreloadRuntime});
    // After the thread-control step measures which runtime serves the provider, before the first call that could start it.
    (void)table.insertPrepareStep("detect_thread_control", {.name = "refuse_runtime", .every_swap = false, .run = &stepRefuseRuntime});
}

void setRebindForTesting(bool enabled) { g_rebind_enabled.store(enabled, std::memory_order_relaxed); }

void setRuntimeCheckForTesting(bool enabled) { g_runtime_check_enabled.store(enabled, std::memory_order_relaxed); }

void setRebindUnsupportedForTesting(bool unsupported) { g_rebind_unsupported.store(unsupported, std::memory_order_relaxed); }

} // namespace blasius::detail
