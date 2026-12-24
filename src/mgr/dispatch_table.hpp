// SPDX-License-Identifier: Apache-2.0
/**
 * @file dispatch_table.hpp
 * @brief Runtime dispatch table: one Slot per index width of the dense
 *        Surface (LP64, ILP64), each with its own Active provider.
 *
 * Every provider used at a width gets an immutable symbol table, one
 * entry per dispatched routine (routine_index.hpp), filled lazily and
 * never changed once filled. A Slot is one atomic pointer to the Active
 * provider's table, so a Swap is a single store and a stub call is one
 * acquire load, one indexed load and one indirect call
 * (stub_dispatch.hpp). Tables are retained after a Swap away, so
 * swapping back costs nothing and an in-flight call never reads freed
 * memory.
 *
 * A Swap prepares the incoming provider through an ordered list of
 * named steps (open, check it responds, detect thread control, attach
 * the Gap fallback, apply the requested thread count) and publishes
 * only when all of them succeed; otherwise the Active provider is
 * untouched. See detail::PrepareStep for the hook point other work
 * inserts into.
 *
 * A Gap (a routine the Active provider cannot serve) is decided when
 * its entry is filled: the entry gets the Baseline provider's pointer
 * (ADR 0008), so the stub's load-and-call shape has no extra branch.
 * The Baseline provider is opened lazily, on the first Gap hit.
 *
 * A LAPACKE or CBLAS routine the Active provider serves through the LAPACKE
 * or CBLAS Adapter (its `lapacke` or `cblas` field)
 * is decided the same way: the entry gets the routine's composite entry, which runs the
 * whole call on one provider (lapacke_route.hpp). For such a call the
 * "start" of the call, for Swap purposes, is entry into the composite.
 */
#ifndef BLASIUS_MGR_DISPATCH_TABLE_HPP
#define BLASIUS_MGR_DISPATCH_TABLE_HPP
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "consumer_scan.hpp"
#include "discovery.hpp"
#include "dynamic_loader.hpp"
#include "elf_rebind.hpp"
#include "errors.hpp"
#include "lapacke_route.hpp"
#include "logging.hpp"
#include "provider_config.hpp"
#include "resolver.hpp"
#include "routine_index.hpp"
#include "symbol_modifer.hpp"
#include "thread_control.hpp"

namespace blasius {

/**
 * @brief How BLASius obtained a provider's entry points (GLOSSARY: Binding mode).
 *
 * RuntimeLoad: BLASius mapped it. DynamicLink: the loader (or another component) had mapped it
 * before BLASius opened it, so it was adopted with RTLD_NOLOAD (ADR 0003). StaticLink: linked into
 * a Consumer and registered at build time through blasius_register_provider (ADR 0003). Preload:
 * taken by the `preload` provider source from an object preloaded into the process
 * (preload_source.hpp).
 */
enum class BindingMode : std::uint8_t { RuntimeLoad, DynamicLink, StaticLink, Preload };

/**
 * @brief What provider isolation did when a provider was first prepared (ADR 0001).
 *
 * Durations are nanoseconds.
 */
struct IsolationReport {
    bool primed{false};              /**< the prime hook ran */
    bool rebound{false};             /**< rebinding ran (Linux ELF only) */
    bool initialised{false};         /**< the init hook ran */
    std::size_t owned_objects{0};    /**< objects rebinding treated as the provider's own */
    std::size_t rebound_slots{0};    /**< relocations repointed at the provider's own definitions */
    std::size_t collisions{0};       /**< exports also defined elsewhere (provider mapped before BLASius) */
    bool collisions_expected{false}; /**< the provider is a Consumer's DT_NEEDED: logged at Info, not Warning */
    std::string collision_note;      /**< examples and the other objects, empty without collisions */
    std::string platform_note;       /**< e.g. a macOS flat-namespace provider */
    std::uint64_t prepare_ns{0};     /**< the whole first prepare */
    std::uint64_t open_ns{0};
    std::uint64_t prime_ns{0};
    std::uint64_t rebind_ns{0};
    std::uint64_t init_ns{0};
};

/** @brief Introspection of one Slot. */
struct SlotInfo {
    bool active{false};        /**< whether the Slot has an Active provider */
    std::string provider_name; /**< library file name; the registered name under static link */
    std::string library_path;  /**< as configured (path or soname) */
    std::string prefix;        /**< Symbol mangling: prefix */
    std::string suffix;        /**< Symbol mangling: suffix */
    BindingMode binding_mode{BindingMode::RuntimeLoad};
    ThreadControlKind thread_control{ThreadControlKind::Unknown};
    ThreadControlMode thread_control_mode{ThreadControlMode::None}; /**< what the Slot's provider does with a requested count */
    std::string serving_runtime; /**< path of the OpenMP runtime that serves the provider; empty when it is not OpenMP-served */
    std::uint64_t swap_count{0}; /**< successful publishes on this Slot, including the first */
    IsolationReport isolation{}; /**< the Active provider's first prepare */
    /**
     * @brief The most recent Swap on this Slot that failed: its status and why (for a refusal,
     *        which provider it conflicts with).
     *
     * Ok / empty when none has.
     */
    Status last_failure_status{Status::Ok};
    std::string last_failure;
    /**
     * @brief What the Consumer scan found at this Slot's most recent publish (a Swap or first-use
     *        resolution): each Consumer whose standard names at this width bind outside BLASius.
     *
     * Empty with none, and before the first publish.
     */
    std::vector<BypassEntry> bypasses;
};

/**
 * @brief What a call does when the Active provider lacks the routine (ADR 0008).
 *
 * Process-wide; the default is Baseline.
 */
enum class OnMissing : std::uint8_t {
    Baseline, /**< serve the Gap from the Baseline provider, opened lazily */
    Abort,    /**< log and abort at call time; an unusable named provider is a hard failure */
};

/**
 * @brief A Surface of the dense API.
 *
 * A Gap never crosses from one to the other.
 */
enum class Surface : std::uint8_t { Cblas, Lapacke };

/** @brief How a routine is reached on one width. */
enum class Route : std::uint8_t {
    Native,      /**< the Active provider exports it */
    GapBaseline, /**< a Gap, served by the Baseline provider ("gap->baseline") */
    Adapter,     /**< a LAPACKE routine served by the LAPACKE Adapter over the Active provider's Fortran LAPACK */
    /**
     * @brief A Gap served by a pinned Adapter entry over the Baseline provider's Fortran LAPACK
     *        or BLAS ("baseline_adapter"; ADR 0008).
     */
    BaselineAdapter,
    /**
     * @brief Unserved: a Gap the Baseline provider cannot serve either. A LAPACKE call with an
     *        `info` return gets BLASIUS_LAPACK_INFO_UNSERVED; any other C call aborts.
     */
    Unserved,
};

/** @brief Which provider serves one routine, and by which route. */
struct RoutineRoute {
    std::string routine; /**< canonical base name */
    Route route{Route::Unserved};
    std::string provider; /**< library path of the serving provider; empty when Unserved */
};

/** @brief The Active provider's coverage of one Surface at one width. */
struct CoverageReport {
    Surface surface{Surface::Cblas};
    config::IndexWidth width{config::IndexWidth::LP64};
    bool active{false};            /**< false when the Slot has no Active provider; the rest is then empty */
    std::string active_provider;   /**< library path */
    std::string baseline_provider; /**< library path; empty when no Baseline provider could be opened */
    /**
     * @brief Dispatched routines on the Surface.
     *
     * LAPACKE_set_nancheck and LAPACKE_get_nancheck are BLASius's own, not dispatched, and not
     * counted.
     */
    std::size_t routine_count{0};
    std::size_t native_count{0};  /**< of those, exported by the Active provider */
    std::size_t adapter_count{0}; /**< of those, served by the LAPACKE Adapter over the Active provider's Fortran LAPACK */
    /**
     * @brief Every routine the Active provider serves neither natively nor through the Adapter, in
     *        index order: native_count + adapter_count + gaps.size() == routine_count.
     */
    std::vector<RoutineRoute> gaps;
};

/**
 * @brief A test override of where the Baseline provider comes from: its candidate configurations
 *        for a width, tried in order, the first that prepares being used.
 *
 * Without one (the default) the Baseline provider is the Slot's resolved `baseline=`, with the
 * Shipped baseline under it.
 */
using BaselineSource = std::vector<config::ProviderConfig> (*)(config::IndexWidth);

/**
 * @brief Called once, by the call that first uses a DispatchTable, after the process-wide fields
 *        are applied and outside every lock (the eager load).
 */
using FirstUseHook = void (*)(void* context);

/**
 * @brief What a lookup returns: a pointer, or why there is none.
 *
 * A pointer from a successful lookup is pinned to the provider table it came
 * from. It does not follow a Swap, and it stays valid for the process
 * lifetime: tables are retained, and a provider's library is mapped
 * RTLD_NODELETE and never closed. (A private DispatchTable made for a test
 * frees its tables when destroyed; the pointers outlive that only because the
 * mapping does.)
 */
struct Lookup {
    /**
     * @brief Ok with a pointer; NoProvider when the Slot has no Active provider; Unserved when
     *        neither the provider nor its Baseline provider serves the routine; SymbolNotFound when
     *        nothing can serve another name, or for a Gap under `on_missing=abort`; InvalidConfig for
     *        a named lookup with no library path.
     *
     * A named lookup also returns whatever its prepare returned (LibraryNotFound, a refusal,
     * IsolationFailed, ...).
     */
    Status status{Status::NoProvider};
    void* fn{nullptr};
    /**
     * @brief Named lookup only: why prepare failed ("step: status: detail"), for logs and error
     *        messages.
     *
     * Empty otherwise.
     */
    std::string detail;

    [[nodiscard]] bool found() const { return fn != nullptr; }

    /**
     * @brief Typed access: Sig is the plain function type, e.g. `lookup("cblas_dasum",
     *        w).as<double(const int, const double*, const int)>()`.
     */
    template <class Sig>
    [[nodiscard]] Sig* as() const {
        return reinterpret_cast<Sig*>(fn);
    }
};

class DispatchTable;

namespace detail {

/**
 * @brief One provider at one index width: its library handle, what prepare learned about it, and
 *        its symbol table.
 *
 * Everything but the two entry arrays is written only while the table is being prepared,
 * before any stub can see it, and is read-only from the publish on. Each
 * entry goes from null to a resolved pointer exactly once (a CAS) and never
 * changes again. A table is never freed while its DispatchTable lives.
 */
struct SymbolTable {
    /**
     * @brief Hot: indexed by DenseRoutine.
     *
     * First member so the stub's indexed load needs no offset beyond the routine's.
     */
    std::array<std::atomic<void*>, kDenseRoutineCount> entries{};
    /** @brief Hot too: the provider's Fortran routines, indexed by FortranRoutine (ADR 0014). */
    std::array<std::atomic<void*>, kFortranRoutineCount> fortran_entries{};

    config::ProviderConfig cfg{};
    DLMgr loader;
    /** @brief The provider's thread-control family and setters (thread_control.hpp), found at its first prepare. */
    ThreadControlState tc{};

    /**
     * @brief Set by the `gap_fallback` prepare step: the table that serves this provider's Gaps
     *        from its Baseline provider.
     *
     * Null on a Baseline provider's own table, and on one whose Gap step did not run.
     */
    DispatchTable* gap_owner{nullptr};
    /**
     * @brief Set by the `lapacke_source` prepare step under lapacke=auto|adapter or
     *        cblas=auto|adapter: the provider's Fortran symbol table, which both Adapters call
     *        through.
     *
     * Null under lapacke=native and cblas=native, on a Baseline provider's table (a Gap is served natively), and in
     * a build without the Adapter.
     */
    FortranTablePtr fortran;
    /**
     * @brief The provider's own LAPACKE_set_nancheck, when it exports one and its native LAPACKE
     *        may serve calls (lapacke != adapter).
     */
    void (*nancheck_set)(int){nullptr};
    BindingMode binding{BindingMode::RuntimeLoad};
    IsolationReport isolation{};
    /**
     * @brief The LLVM-family OpenMP runtime object that serves this provider, found by the
     *        `refuse_runtime` prepare step; empty (null base) when none does.
     *
     * Read by another provider's prepare, under the registry lock, to refuse a second LLVM-family
     * runtime object in the process.
     */
    isolation::LlvmRuntimeObject llvm_runtime{};
    /**
     * @brief Objects mapped just before the open: a runtime load owns only objects new since then,
     *        and with no preset layers its new objects in the provider's directory.
     */
    isolation::LoadedObjects mapped_before{};
};

/**
 * @brief One provider prepared at some width, for the refusals that look across widths and
 *        providers.
 *
 * Tables are never freed, so the pointer stays valid.
 */
struct PreparedProvider {
    const SymbolTable* table{nullptr};
    config::IndexWidth width{};
    const void* handle{nullptr}; /**< set once `open` succeeded, under the registry lock */
};

/**
 * @brief Every provider a DispatchTable has prepared (or is preparing), both widths.
 *
 * A refusal check and its reservation happen under one lock, so two concurrent Swaps on different
 * widths cannot both pass a pairwise refusal.
 */
struct PreparedRegistry {
    LogDeferringMutex mtx;
    std::vector<PreparedProvider> entries;
};

/** @brief Index of a width's Slot in the per-width arrays. */
constexpr std::size_t slotIndex(config::IndexWidth width) { return width == config::IndexWidth::ILP64 ? 1 : 0; }

/**
 * @brief The Active provider's table per dense Slot (LP64, ILP64); null until the first publish.
 */
struct ActiveTables {
    std::array<std::atomic<SymbolTable*>, 2> dense{};
};

/**
 * @brief The process-wide table's Slots, read by every stub.
 *
 * Constant-initialised and trivially destructible, so a stub called during static destruction still
 * finds it.
 */
inline constinit ActiveTables g_active_tables{};

/**
 * @brief Test hook: provider symbol lookups (dlsym) made by every DispatchTable in the process so
 *        far.
 */
std::uint64_t symbolLookupCount();

/**
 * @brief Test hook: provider libraries opened by every DispatchTable in the process so far, whether
 *        for a Swap or as a Baseline provider.
 */
std::uint64_t libraryOpenCount();

/**
 * @brief Address of `symbol` (verbatim, mangling already applied) in the provider of `t`: through
 *        dlsym on its library, or, for a provider registered at build time (static link), from its
 *        registered table.
 *
 * Null when absent.
 */
void* providerSymbol(SymbolTable& t, const char* symbol);

/** @brief What a prepare step works on: the incoming provider, not yet visible to any stub. */
struct PrepareContext {
    config::IndexWidth width{};
    SymbolTable& incoming;
    /** @brief The table preparing it. */
    DispatchTable& table;
    /**
     * @brief True when the incoming provider is being opened as the Baseline provider of a Gap,
     *        through the same steps as a Swap, rather than to be published.
     */
    bool baseline{false};
    /**
     * @brief True when this Swap opened the provider.
     *
     * False when swapping back to a retained provider, whose first-prepare steps already ran.
     */
    bool first_prepare{false};
    /** @brief The process-wide requested thread count, if one has been set. */
    std::optional<int> requested_threads;
    /** @brief Providers prepared so far by this DispatchTable, both widths. */
    PreparedRegistry& prepared;
    /**
     * @brief True when the incoming provider is a candidate of the Best-available search (`auto`,
     *        ADR 0007): a refusal is logged at Info, and a provider loaded elsewhere whose exports
     *        collide with global scope is refused (IsolationFailed) where a named one only warns.
     */
    bool best_available{false};
};

/**
 * @brief One named step of Swap prepare.
 *
 * A step that returns a Failure fails the Swap: the incoming provider is not published and
 * the Active provider keeps serving.
 *
 * The default sequence is
 *
 *     refuse_conflicts -> preload_runtime -> open -> prime -> rebind -> init -> lapacke_source
 *       -> check_responds -> detect_thread_control -> gap_fallback -> refuse_runtime
 *       -> apply_thread_count -> apply_nancheck
 *
 * `lapacke_source` attaches the provider's Fortran symbol table under
 * lapacke=auto|adapter or cblas=auto|adapter and checks that it serves some
 * LAPACKE and some CBLAS (a provider that serves none of a
 * Surface is never a failure, on_missing=abort included: one Warning, and every
 * routine of that Surface is a Gap). `apply_nancheck` hands a set `nancheck` field to
 * the provider's own LAPACKE_set_nancheck, like the thread count.
 *
 * Provider isolation (ADR 0001, provider_isolation.hpp) owns
 * `refuse_conflicts`, which must run before the dlopen, inserts `preload_runtime`
 * after it (an OpenMP runtime a threaded file leaves undefined) and prime,
 * rebind and init after `open` with DispatchTable::insertPrepareStep(). Other
 * work inserts its own steps the same way. `gap_fallback` is such an
 * insertion: it attaches the Gap fallback, and does nothing for a provider
 * being opened as the baseline.
 */
struct PrepareStep {
    /** @brief Short name, used in logs and as an insertion anchor. */
    std::string_view name;
    /**
     * @brief False: runs only on the Swap that opens the provider (first_prepare).
     *
     * True: runs on every Swap to it, including swaps back.
     */
    bool every_swap;
    Outcome (*run)(PrepareContext&); /**< The step; a Failure stops the prepare and keeps the old provider. */
};

/**
 * @brief The cold half of the per-thread re-apply hook (thread_control.hpp): this thread's copy of
 *        the generation is stale, so deliver the requested count through `table`'s per-thread
 *        setters, and its Baseline provider's, then record `generation` as seen.
 *
 * Does nothing but record the generation when no count has been requested.
 */
[[gnu::noinline, gnu::cold]] void syncThreadCount(config::IndexWidth width, SymbolTable& table, std::uint64_t generation);

/**
 * @brief Cold half of a stub call (stub_dispatch.hpp): runs first-use resolution when the Slot has
 *        no Active provider, fills the routine's entry, and aborts when there is still nothing to
 *        call.
 */
[[gnu::noinline, gnu::cold]] void* resolveStubSlow(config::IndexWidth width, DenseRoutine routine);

/** @brief The same for a Fortran entry point (fortran_stubs.cpp). */
[[gnu::noinline, gnu::cold]] void* resolveStubSlow(config::IndexWidth width, FortranRoutine routine);

/** @brief `routine`'s entry in `table`. */
inline std::atomic<void*>& entryOf(SymbolTable& table, DenseRoutine routine) { return table.entries[static_cast<std::size_t>(routine)]; }
/** @brief `routine`'s entry in `table`. */
inline std::atomic<void*>& entryOf(SymbolTable& table, FortranRoutine routine) {
    return table.fortran_entries[static_cast<std::size_t>(routine)];
}

/**
 * @brief Cold half of a composite entry (lapacke_route.hpp): fills `routine` in the process-wide
 *        table `table` read by the composite, or, when that was null, in the Active table first-use
 *        resolution gives (stored back into `table`).
 *
 * Aborts, as a stub would, when nothing can serve the routine.
 */
[[gnu::noinline, gnu::cold]] void* fillCompositeSlow(SymbolTable*& table, config::IndexWidth width, DenseRoutine routine);

/** @brief The process-wide tables' first-use hook (configuration.cpp): the eager load. */
void processFirstUse(void* context);

/** @brief The resolver's width for an index width. */
constexpr config::width resolverWidth(config::IndexWidth w) {
    return w == config::IndexWidth::ILP64 ? config::width::ilp64 : config::width::lp64;
}

} // namespace detail

/**
 * @brief The dense Surface's dispatch: one Slot per index width, its Active
 *        provider, Swaps, Gaps and introspection.
 *
 * The exported stubs read the process-wide instance() through
 * stub_dispatch.hpp; tests and embedding build private tables. See the file
 * comment for how tables, Swaps and Gaps work.
 *
 * Thread safety: calls (stub reads) are lock-free and may race any Swap;
 * Swaps, first-use resolution and Gap filling on one width are serialised by
 * that Slot's mutex, and the two widths are independent.
 */
class DispatchTable {
  public:
    /**
     * @brief A private table with its own Slots and its own configuration resolver (default
     *        options: the real environment and config file), for tests and embedding.
     *
     * The weak stubs always dispatch through instance().
     */
    DispatchTable();
    /** @brief A private table whose own resolver uses `options`. */
    explicit DispatchTable(config::resolver_options options);
    /**
     * @brief A private table resolving through `resolver`, which must outlive it (shared with a
     *        private SparseSlots in tests).
     */
    explicit DispatchTable(config::resolver& resolver);
    /** @brief Release the tables (process-wide tables are never destroyed). */
    ~DispatchTable();

    DispatchTable(const DispatchTable&) = delete;
    DispatchTable(DispatchTable&&) = delete;
    DispatchTable& operator=(const DispatchTable&) = delete;
    DispatchTable& operator=(DispatchTable&&) = delete;

    /**
     * @brief Process-wide table used by the weak stubs, resolving through
     *        config::process_resolver().
     *
     * Never destroyed.
     */
    static DispatchTable& instance();

    /** @brief The configuration resolver this table resolves its Slots through. */
    config::resolver& resolver() { return resolver_; }

    /**
     * @brief Swap the Active provider of the Slot selected by cfg.index_width: an Application
     *        action, made by `who`.
     *
     * Prepares the incoming provider fully, then publishes it with one store. On any failure the
     * Active provider is unchanged and the error's Status names the cause (InvalidConfig, LibraryNotFound,
     * SymbolNotFound when it does not respond, or whatever an inserted step returns). Concurrent
     * Swaps on one width are serialised and the last publish wins; Swaps on different widths are
     * independent. Calls already in flight finish on the old provider.
     *
     * Logged at Info with the caller and the old and new provider. A Swap
     * that publishes is recorded in the resolver as an Application override
     * of the Slot's provider (provenance `application`, `who`) and resolves
     * the Slot, so a later Consumer default returns already_resolved.
     *
     * Before publishing, the read-only Consumer scan (consumer_scan.hpp)
     * runs, or reuses its last result when no object was loaded or unloaded
     * since. A Swap still publishes when it finds Consumers whose standard
     * names at this width bind outside BLASius, and returns
     * Published::WithBypass (Status SwappedWithBypass) instead of Clean; slotInfo() lists them, and a Warning
     * names them. First-use resolution goes through the same path.
     */
    SwapResult swap(const config::ProviderConfig& cfg, const config::caller_info& who = {});

    /**
     * @brief Former name of swap(), kept for existing callers.
     *
     * Same semantics.
     */
    SwapResult loadProvider(const config::ProviderConfig& cfg) { return swap(cfg); }

    /**
     * @brief Swap `width` to the provider `choice` names (a resolved provider identity), trying its
     *        candidates in order.
     *
     * Nothing is recorded in the resolver: the caller has recorded, or will record, the request.
     * The error of the last candidate tried when none prepares; InvalidConfig when the choice has
     * no candidate here (a word with no shared artifact on this platform).
     *
     * `auto` is a Swap to the best available provider: the Best-available
     * search over the Slot's current `auto_order`, ending at the Baseline
     * provider, as at first use (loadDefaultProvider()).
     */
    SwapResult swapTo(config::IndexWidth width, const config::provider_choice& choice, const config::caller_info& who = {});

    /**
     * @brief First-use resolution of `width`, run now even when the Slot has an Active provider:
     *        resolve the Slot's configuration (freezing it) and Swap to its provider, else run the
     *        Default search (the Baseline provider, then the Shipped baseline).
     *
     * A configured provider that cannot be used falls back to the Default search with a Warning,
     * or, under on_missing=abort, is a hard failure (NoProvider, nothing loaded).
     *
     * `provider = auto` runs the Best-available search (ADR 0007): each word
     * of the Slot's effective `auto_order` in turn, through the same
     * discovery and prepare as a named word, with the `threading=`, `omp=`,
     * `binding=`, `lapacke=` and `cblas=` keys written on `auto`. A
     * word that cannot honour them is skipped. A word that finds nothing, fails
     * to load or prepare, is refused, or was loaded elsewhere with exports
     * that collide with global scope is skipped with an Info; the first that
     * publishes wins (Info, and the Slot's introspection). The list ends at
     * the Baseline provider (the Default search), without a Warning. Each
     * width searches on its own.
     * Published::WithBypass when the provider published and the Consumer scan
     * found a Bypass at this width.
     */
    SwapResult loadDefaultProvider(config::IndexWidth width);

    /**
     * @brief First-use resolution only if the Slot has no Active provider, checked under the
     *        width's lock, so it never replaces a provider another thread has just published.
     *
     * A value when the Slot has (or now has) one; NoProvider otherwise.
     */
    expected<void, Status> ensureProvider(config::IndexWidth width);

    /** @brief Open the Baseline provider of `width` now (the eager load); true when one is open. */
    bool openBaseline(config::IndexWidth width) { return baselineTable(width) != nullptr; }

    /**
     * @brief Load candidates for `choice` at `width`, as this table would try them: the `preload`
     *        source's pick when the choice selects it, otherwise providers::candidatesFor() with
     *        this table's discovery context, whose environment reader is the resolver's (secure_env
     *        by default).
     */
    std::vector<config::ProviderConfig> candidates(const config::provider_choice& choice, config::IndexWidth width) const;

    /**
     * @brief Test hook: discover one-word providers through `ctx` (a fake filesystem root and
     *        environment) in place of the real ones.
     *
     * An empty `ctx.env` still reads through the resolver. Call before the table is used; nothing
     * exported calls it.
     */
    void setDiscovery(providers::DiscoveryContext ctx);

    /**
     * @brief Library path of the open Baseline provider of `width`; empty when none is open.
     *
     * Opens nothing.
     */
    std::string baselinePath(config::IndexWidth width) const;

    /**
     * @brief Library path the Baseline provider has, or would have: the open one, or the source's
     *        first candidate.
     *
     * Empty when there is none.
     */
    std::string baselineName(config::IndexWidth width);

    /**
     * @brief Spec lookup: the entry point dispatch would call now for a canonical base name at
     *        `width`.
     *
     * Dispatched routines go through (and fill) the Active provider's symbol table: native, or a
     * Gap's Baseline pointer (ADR 0008). Other names are looked up directly in the Active provider.
     * The pointer is pinned to the provider that is Active at the lookup and does not follow a Swap
     * (see Lookup).
     *
     * On an empty Slot a lookup runs first-use resolution, as a call would,
     * so it returns what the first call would run;
     * NoProvider only when nothing can be loaded. SymbolNotFound when nothing
     * can serve the name, also under on_missing=abort, where there is no
     * fallback. Never aborts: that is the stubs' job, at call time.
     *
     * For a LAPACKE routine the provider serves through the LAPACKE Adapter,
     * the provider's pinned Adapter entry (lapacke_route.hpp), never the
     * composite entry, which follows the Active provider; Unsupported when
     * the pool of pinned slots has none for the provider.
     * LAPACKE_set_nancheck and LAPACKE_get_nancheck return BLASius's own
     * exported functions.
     */
    Lookup lookup(std::string_view base_name, config::IndexWidth width);

    /**
     * @brief Raw lookup: `symbol_name` verbatim (no Symbol mangling) in the Active provider, for
     *        provider-native extensions (MKL_*, omp_*, ...).
     *
     * SymbolNotFound when the provider does not export it. Same first-use resolution and pinning as
     * lookup(); the symbol table is not involved.
     */
    Lookup lookupRaw(std::string_view symbol_name, config::IndexWidth width);

    /**
     * @brief Named lookup without publish: the same as lookup(), but against the provider
     *        `provider` names (its index_width selects the width), not the Active one.
     *
     * The provider is prepared through the full Swap prepare path (every step: refusals, open,
     * isolation, responsiveness, thread control, Gap fallback, requested thread count) and
     * retained, but not published: the Active provider, the Swap counter and Slot introspection do
     * not move, and a failure is not recorded as a Swap failure. A Gap goes to the Baseline
     * provider as it would for a Swap to the same provider.
     *
     * A later Swap to the same provider reuses the retained table, and a
     * prepared provider counts as loaded for the refusals that look across
     * providers. On a prepare failure the status is the prepare's and nothing
     * is retained. Serialised with Swaps on the width for the prepare only;
     * the lookup itself is lock-free.
     */
    Lookup lookupNamed(const config::ProviderConfig& provider, std::string_view base_name);

    /**
     * @brief Named lookup of the provider `choice` names (a resolved provider identity) at `width`:
     *        its candidates are prepared in order, as swapTo() tries them, and the first that
     *        prepares is looked up.
     *
     * The status of the last candidate's prepare when none prepares; InvalidConfig when the choice
     * has no candidate here (`auto`, a word with no shared artifact on this platform). Otherwise as
     * lookupNamed(ProviderConfig, ...).
     */
    Lookup lookupNamed(const config::provider_choice& choice, config::IndexWidth width, std::string_view base_name);

    /** @brief Thread-control family of the Active provider; Unknown when the Slot has none. */
    ThreadControlKind threadControlKind(config::IndexWidth width);

    /**
     * @brief Deliver `num_threads` to one width's Active provider and its Baseline provider now:
     *        the process-wide setter, and the per-thread setters on the calling thread.
     *
     * Records nothing and bumps no generation (setNumThreads(int) does both). NoProvider when the
     * Slot is empty; SymbolNotFound when the provider's control kind is none.
     */
    expected<void, Status> setNumThreads(int num_threads, config::IndexWidth width);

    /**
     * @brief Single endpoint: an Application override of `threads`, recorded in the resolver; then
     *        record `num_threads` as the requested count (0 is the physical cores in the CPU
     *        affinity mask now), bump the thread generation so every thread re-applies it on its
     *        next call, and apply the process-wide setters to each Active provider.
     *
     * SymbolNotFound only when providers are active and none could be controlled.
     */
    expected<void, Status> setNumThreads(int num_threads);

    /**
     * @brief The endpoint's `get`: BLASius's requested count (the resolved one for a request of 0),
     *        or 0 when none has been requested.
     *
     * Never asks a provider and never loads one. Before first use it reads the configuration
     * (`BLASIUS_THREADS`, the file, a Consumer default) without freezing it.
     */
    int getNumThreads();

    /** @brief The requested count, once one has been recorded (nullopt otherwise). */
    std::optional<int> requestedThreads() const;

    /**
     * @brief The Active provider's own count, as the calling thread sees it: 0 when the Slot is
     *        empty, 1 when its control kind is none. Diagnostics and tests; the endpoint never
     *        asks a provider.
     */
    int providerNumThreads(config::IndexWidth width);

    /**
     * @brief The count a tool should see as "the thread limit" (blasius_get_effective_num_threads()):
     *        the requested count when there is one, else the Active provider's own count as the
     *        calling thread sees it (dense LP64 first, then ILP64), else the physical cores in the
     *        CPU affinity mask. Never below 1.
     *
     * Read-only: it records nothing, bumps no generation, and loads no provider.
     */
    int effectiveNumThreads();

    /** @brief The open Baseline provider of a width, or null when no Gap has opened one. */
    detail::SymbolTable* baselineIfOpen(config::IndexWidth width) const;

    /**
     * @brief Process-wide missing-routine policy: the resolved `on_missing` field (`baseline` |
     *        `abort`), applied at first use.
     *
     * Changing it affects Gaps filled afterwards, not entries already filled.
     */
    OnMissing onMissing() const { return on_missing_.load(std::memory_order_relaxed); }
    /**
     * @brief An Application override of `on_missing`: recorded in the resolver and applied at once.
     */
    void setOnMissing(OnMissing mode);
    /** @brief Apply a value the resolver already holds (no request is recorded). */
    void applyOnMissing(OnMissing mode) { on_missing_.store(mode, std::memory_order_relaxed); }

    /**
     * @brief What an Unserved Fortran routine with an INFO argument does: the resolved
     *        `fortran.unserved` field, applied at first use.
     *
     * As for onMissing(), a change affects entries filled afterwards.
     */
    config::fortran_unserved fortranUnserved() const { return fortran_unserved_.load(std::memory_order_relaxed); }
    /** @brief Apply a value the resolver already holds (no request is recorded). */
    void applyFortranUnserved(config::fortran_unserved mode) { fortran_unserved_.store(mode, std::memory_order_relaxed); }

    /**
     * @brief The process-wide `nancheck` field as applied to providers: nullopt while no source
     *        sets it, so every provider keeps its own NaN check and the Adapter follows netlib (on
     *        unless LAPACKE_NANCHECK=0).
     */
    std::optional<bool> nancheck() const;
    /**
     * @brief Apply a `nancheck` value the resolver already holds (no request is recorded): set on
     *        the LAPACKE Adapter, on every Active provider and open Baseline provider that exports
     *        LAPACKE_set_nancheck, and on every provider prepared from now on (the `apply_nancheck`
     *        prepare step).
     */
    void applyNancheck(bool on);

    /**
     * @brief Replace where the Baseline provider comes from (tests); null goes back to the resolved
     *        `baseline=`.
     *
     * An already-open Baseline provider is retired, not closed (entries filled from it keep calling
     * it); the next Gap hit opens one from the new source.
     */
    void setBaselineSource(BaselineSource source);

    /**
     * @brief Retire the open Baseline providers so the next Gap hit opens one from the
     *        configuration as it is now (an Application override of `baseline` after resolution
     *        applies from then on).
     */
    void retireBaseline() { setBaselineSource(baseline_source_override()); }

    /** @brief Install the first-use hook (the eager load). instance() installs the process one. */
    void setFirstUseHook(FirstUseHook hook, void* context);

    /**
     * @brief First use: resolve and apply the process-wide fields (on_missing, fortran.unserved, threads, log) once,
     *        then run the first-use hook.
     *
     * Every call that may load a provider runs it first; callers hold no Slot lock.
     */
    void ensureFirstUse();

    /**
     * @brief Apply a thread count the resolver already holds (no request recorded):
     *        setNumThreads(int) without the record.
     */
    expected<void, Status> applyNumThreads(int num_threads);

    /**
     * @brief Coverage of one Surface at one width: the Active provider's Gaps and where each goes.
     *
     * On demand: probes every routine of the Surface with a symbol lookup (a few ms), changes no
     * table entry, and is serialised with Swaps on that width. When the Active provider has a Gap
     * it opens the Baseline provider, to see whether it can serve it.
     */
    CoverageReport coverage(Surface surface, config::IndexWidth width);

    /**
     * @brief Coverage of the whole dense Slot at `width` (CBLAS and LAPACKE, in index order) in one
     *        pass under one lock, so a Swap cannot split it.
     *
     * `surface` in the report is meaningless.
     */
    CoverageReport coverage(config::IndexWidth width);

    /**
     * @brief Which provider serves `base_name` on `width`, and by which route. nullopt when the
     *        name is not a dispatched routine.
     *
     * With no Active provider the route is Unserved. Same probing and locking as coverage().
     */
    std::optional<RoutineRoute> routeOf(std::string_view base_name, config::IndexWidth width);

    /** @brief Whether the Slot for `width` has an Active provider. */
    bool hasProvider(config::IndexWidth width) const;

    /** @brief Introspection of the Slot for `width`. */
    SlotInfo slotInfo(config::IndexWidth width) const;

    /** @brief Names of the prepare steps, in the order a Swap runs them. */
    std::vector<std::string_view> prepareSteps() const;

    /**
     * @brief Insert `step` into the prepare sequence right after the step named `after`.
     *
     * InvalidConfig when no step has that name. Serialised with Swaps on both widths.
     */
    expected<void, Status> insertPrepareStep(std::string_view after, const detail::PrepareStep& step);

    /**
     * @brief Test hook: unpublish both Slots and forget the requested thread count.
     *
     * Prepared providers stay retained (calls in flight may still be using them, and lookup
     * pointers stay valid), so a later Swap back to one of them is free. Nothing exported calls it.
     */
    void reset();

  private:
    friend void* detail::resolveStubSlow(config::IndexWidth width, detail::DenseRoutine routine);
    friend void* detail::resolveStubSlow(config::IndexWidth width, detail::FortranRoutine routine);
    friend void* detail::fillCompositeSlow(detail::SymbolTable*& table, config::IndexWidth width, detail::DenseRoutine routine);

    /**
     * @brief The constructor the public ones delegate to.
     * @param active  The Active-table pointers stubs read (process-wide or private).
     * @param shared  A resolver to share, or null to own one built from `options`.
     * @param options The owned resolver's options.
     */
    DispatchTable(detail::ActiveTables& active, config::resolver* shared, config::resolver_options options);

    /** @brief The test override of the Baseline source, read under both baseline locks. */
    BaselineSource baseline_source_override() {
        std::scoped_lock lk(slots_[0].baseline_mtx, slots_[1].baseline_mtx);
        return baseline_source_;
    }

    /**
     * @brief Baseline candidates for `width`: the test override (when `with_override`; callers then
     *        hold a baseline_mtx), or the resolved `baseline=` (`configured`, with its text in
     *        `configured_text`) and the Shipped baseline under it (`floor`).
     */
    struct BaselinePlan {
        std::vector<config::ProviderConfig> configured; /**< The resolved `baseline=` candidates. */
        std::vector<config::ProviderConfig> floor;      /**< The Shipped baseline under them. */
        std::string configured_text;                    /**< `baseline=` as text, for logs. */
    };
    /**
     * @brief The Baseline candidates for a width.
     * @param width         The width.
     * @param with_override Whether the test override applies (callers then hold a baseline_mtx).
     * @return The plan.
     */
    BaselinePlan baselinePlan(config::IndexWidth width, bool with_override = true);

    /**
     * @brief One index width's state: its retained tables, Swap count, Baseline
     *        provider and last failure.
     */
    struct Slot {
        mutable LogDeferringMutex mtx;                              /**< serialises Swaps on this width */
        std::vector<std::unique_ptr<detail::SymbolTable>> retained; /**< every provider prepared here */
        std::atomic<std::uint64_t> swaps{0};                        /**< publishes so far, including the first */

        /**
         * @brief The Baseline provider for Gaps at this width, opened on the first Gap hit.
         *
         * `baseline` is published once (release) under `baseline_mtx` and never replaced;
         * `baseline_owner` keeps it alive.
         */
        LogDeferringMutex baseline_mtx;
        std::unique_ptr<detail::SymbolTable> baseline_owner;                /**< keeps `baseline` alive */
        std::vector<std::unique_ptr<detail::SymbolTable>> baseline_retired; /**< replaced by setBaselineSource */
        std::atomic<detail::SymbolTable*> baseline{nullptr};                /**< read lock-free when filling a Gap */

        Status last_failure_status{Status::Ok}; /**< guarded by mtx */
        std::string last_failure;               /**< guarded by mtx */
        std::vector<BypassEntry> bypasses;      /**< guarded by mtx; the scan at the last publish */
    };

    /** @brief The Slot of a width. */
    Slot& slot(config::IndexWidth width) { return slots_[detail::slotIndex(width)]; }
    /** @brief The Slot of a width. */
    const Slot& slot(config::IndexWidth width) const { return slots_[detail::slotIndex(width)]; }
    /** @brief The Active table of a width, or null; one acquire load. */
    detail::SymbolTable* active(config::IndexWidth width) const;

    /**
     * @brief Active table for `width`, running the lazy Default search first when the Slot is
     *        empty. nullptr when nothing could be prepared.
     */
    detail::SymbolTable* activeOrDefault(config::IndexWidth width);

    /** @brief Record a published programmatic Swap in the resolver and resolve the Slot. */
    void recordSwap(const config::ProviderConfig& cfg, const config::caller_info& who);

    /**
     * @brief Load candidates for a resolved provider identity at `width`, tried in order.
     *
     * The `preload` source runs here, when the Slot prepares: it yields at most one. Empty, with
     * `status` and `detail` saying why, when there is none.
     */
    struct Candidates {
        std::vector<config::ProviderConfig> list;
        Status status{Status::InvalidConfig};
        std::string detail;
    };
    Candidates candidatesFor(const config::provider_choice& choice, config::IndexWidth width) const;

    /** @brief The `preload` field now (`named` when no source sets it). */
    unsigned preloadFlags() const;

    /**
     * @brief Once per table, at a dense Slot's first-use resolution: one Warning naming the
     *        preloaded objects that define dense names when no dense Slot selects the `preload`
     *        source (or it is off, or not compiled in).
     */
    void notePreloadOffState();

    /**
     * @brief Run the prepare steps on `incoming`.
     *
     * Callers hold slot(width).mtx or slot(width).baseline_mtx (steps_ is written under all four
     * mutexes). A Failure carries "step: status: detail" as its detail, for the Slot's
     * introspection.
     */
    Outcome prepare(detail::SymbolTable& incoming, bool first_prepare, bool baseline, bool best_available = false);

    /**
     * @brief Entry for `routine`, filling it: natively, else (a Gap) with the Baseline provider's
     *        pointer, else (Unserved) with the routine's typed Unserved stub.
     *
     * `at_call` is a stub call. When nothing serves the routine, it stores and returns the
     * routine's Unserved stub (unserved_stubs.hpp) under `on_missing=baseline`, logging once, and
     * aborts for a routine with no stub or under `on_missing=abort`. Without `at_call` (a lookup)
     * nothing is stored or logged: an Unserved routine returns nullptr and sets `*unserved`, and a
     * Gap that `on_missing=abort` refuses returns nullptr alone.
     */
    void* fillRoutine(detail::SymbolTable& t, detail::DenseRoutine routine, bool at_call, bool* unserved = nullptr);

    /**
     * @brief Entry for a Fortran routine at a call, filling it: the provider's own Fortran symbol,
     *        else (a Gap) the Baseline provider's, else (Unserved) the stub that reports through INFO.
     *
     * No Adapter builds a Fortran routine. Aborts on any Gap under `on_missing=abort`, and on an
     * Unserved one when the routine has no INFO argument or `fortran.unserved=abort`.
     */
    void* fillRoutine(detail::SymbolTable& t, detail::FortranRoutine routine);

    /**
     * @brief The Baseline provider for `width`, opening it if this is the first Gap hit. nullptr
     *        when no candidate can be prepared.
     */
    detail::SymbolTable* baselineTable(config::IndexWidth width);

    /** @brief coverage() of one Surface, or of both when `surface` is empty. */
    CoverageReport coverageOf(std::optional<Surface> surface, config::IndexWidth width);

    /**
     * @brief Route of one routine on the Active table `t`, by read-only symbol probes.
     *
     * `baseline` is looked up (opened) at most once per caller, on the first routine the Active
     * provider lacks.
     */
    RoutineRoute probeRoute(detail::SymbolTable& t, detail::DenseRoutine routine, detail::SymbolTable*& baseline, bool& baseline_tried);

    /** @brief Follow a new requested thread count into an open Baseline provider. */
    void applyThreadsToBaseline(config::IndexWidth width, int num_threads);

    /**
     * @brief The retained table for `cfg`, or a freshly prepared and retained one: the prepare half
     *        of a Swap, which neither publishes nor counts.
     *
     * Callers hold slot(cfg.index_width).mtx. On failure nothing is retained and the Failure
     * says why. `best_available`: a candidate of the Best-available search
     * (PrepareContext::best_available).
     */
    expected<detail::SymbolTable*, Failure> prepareRetainedLocked(const config::ProviderConfig& cfg, bool best_available = false);

    /**
     * @brief Entry for `base_name` in `t`: the symbol table's entry for a dispatched routine
     *        (filled, a Gap going to the Baseline provider), a direct lookup otherwise.
     */
    Lookup lookupIn(detail::SymbolTable& t, std::string_view base_name);

    /**
     * @brief discovery_, reading the environment through the resolver unless a test set a reader.
     */
    providers::DiscoveryContext discoveryContext() const;

    // Callers hold slot(width).mtx.
    SwapResult swapLocked(const config::ProviderConfig& cfg, const config::caller_info& who, bool best_available = false);
    SwapResult resolveSlotLocked(config::IndexWidth width);
    /**
     * @brief The Best-available search at `width` over the `auto_order` of `sc` (the Slot's
     *        configuration, for its provenance in logs): the status of the Swap that published, or
     *        nullopt when no word could be used.
     */
    std::optional<Published> bestAvailableLocked(config::IndexWidth width, const config::slot_config& sc, const config::caller_info& who);
    /** @brief The Default search (the Baseline provider, then the Shipped baseline). */
    SwapResult defaultSearchLocked(config::IndexWidth width, const config::caller_info& who);

    static constexpr int kNoThreadRequest = std::numeric_limits<int>::min();

    std::unique_ptr<config::resolver> own_resolver_;
    config::resolver& resolver_;
    providers::DiscoveryContext discovery_; /**< set once, before use (setDiscovery) */
    detail::ActiveTables own_active_{};
    detail::ActiveTables& active_;
    Slot slots_[2]{};
    detail::PreparedRegistry prepared_{};
    std::vector<detail::PrepareStep> steps_; /**< guarded by both Slot mutexes for writes */
    std::atomic<int> requested_threads_{kNoThreadRequest};
    std::atomic<OnMissing> on_missing_{OnMissing::Baseline};
    std::atomic<config::fortran_unserved> fortran_unserved_{config::fortran_unserved::info};
    std::atomic<int> nancheck_{-1};           /**< -1 unset, 0 off, 1 on */
    BaselineSource baseline_source_{nullptr}; /**< guarded by both baseline_mtx; null: configured */

    std::atomic<bool> preload_off_noted_{false};

    LogDeferringMutex first_use_mtx_;
    std::atomic<bool> first_use_done_{false};
    FirstUseHook first_use_hook_{nullptr}; /**< guarded by first_use_mtx_ */
    void* first_use_context_{nullptr};
};

} // namespace blasius

#endif // BLASIUS_MGR_DISPATCH_TABLE_HPP
