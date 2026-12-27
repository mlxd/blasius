// SPDX-License-Identifier: Apache-2.0
/**
 * @file sparse_slots.hpp
 * @brief The sparse Surface's Slots: one per index width (sparse LP64, sparse
 *        ILP64), each with its own Active provider, on the same Swap mechanism
 *        as the dense Slots (ADR 0009, dispatch_table.hpp).
 *
 * Each provider used at a width gets an immutable ProviderEntry, kept
 * for the life of the table. A Slot is one atomic pointer to the Active
 * provider's entry, so a Swap is a single store and creating a matrix
 * costs one acquire load. A Swap prepares the incoming provider through
 * an ordered list of named steps (open the library through the provider
 * registry, check the Adapter responds) and publishes only when all of
 * them succeed; otherwise the Active provider is untouched. Steps are
 * inserted by name, as in DispatchTable::insertPrepareStep.
 *
 * A matrix binds to the entry that was Active when it was created and
 * keeps it until destroyed: entries are never freed, so a Swap never
 * invalidates a matrix, and no operation reads a Slot.
 *
 * Sparse takes no part in `auto` or `blasius bench`, and changing a
 * sparse Slot never touches a dense one (and the reverse): the two
 * Surfaces share only the loaded library, through the registry.
 */
#ifndef BLASIUS_SPARSE_SPARSE_SLOTS_HPP
#define BLASIUS_SPARSE_SPARSE_SLOTS_HPP
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "blasius/blasius_provider_spec.h"
#include "errors.hpp"
#include "library_registry.hpp"
#include "logging.hpp"
#include "provider_config.hpp"
#include "resolver.hpp"
#include "sparse_adapter.hpp"

namespace blasius::sparse {

/** @brief Name of the built-in Baseline provider of the sparse Surface. */
inline constexpr std::string_view kReferenceName = "reference";

/**
 * @brief One provider at one index width.
 *
 * Immutable once published (but for its log-once bits) and never freed while its SparseSlots lives, so a matrix may hold a
 * pointer to it for as long as the table does.
 */
struct ProviderEntry {
    std::string name;
    std::string library_path; /**< as opened; empty when no library backs it */
    blasius_backend backend{BLASIUS_BACKEND_CPU};
    config::IndexWidth width{config::IndexWidth::LP64};
    Adapter* adapter{nullptr};      /**< never null */
    std::unique_ptr<Adapter> owned; /**< the Adapter, unless it is static (the reference provider) */
    providers::LibraryRef library;  /**< keeps the shared library referenced */
    /**
     * @brief The operations whose first Gap was logged: bit `1 << sparse_task` when the Baseline
     *        provider served it, 16 bits higher when `sparse.on_missing=status` refused it.
     *
     * The one thing that changes after publication; it decides nothing but whether to log.
     */
    mutable std::atomic<std::uint32_t> gaps_logged{0};
};

/**
 * @brief How to build the Adapter for a provider name.
 *
 * Registered by name, so a provider is selected by word, the same way as dense.
 */
struct AdapterFactory {
    /**
     * @brief Library to open when the Swap names none; null when the Adapter needs no library. An
     *        empty result means that the provider is not offered on this platform, and fails the Swap.
     */
    std::string (*default_library)(config::IndexWidth width){nullptr};
    /**
     * @brief The Adapter over `lib` (null when default_library gave none), or null when the library
     *        does not respond (missing entry points).
     */
    std::unique_ptr<Adapter> (*create)(providers::SharedLibrary* lib, config::IndexWidth width){nullptr};
};

/** @brief Introspection of one sparse Slot (internal C++ for now, as for dense). */
struct SparseSlotInfo {
    bool active{false};        /**< whether the Slot has an Active provider */
    std::string provider_name; /**< a provider word ("reference", "mkl") */
    std::string library_path;  /**< as opened; empty for the reference provider */
    blasius_backend backend{BLASIUS_BACKEND_UNSET};
    std::uint64_t swap_count{0}; /**< successful publishes on this Slot, including the first */
};

namespace detail {

/** @brief What a prepare step works on: the incoming provider, not yet visible to any matrix. */
struct PrepareContext {
    config::IndexWidth width;      /**< the Slot's width */
    const AdapterFactory& factory; /**< builds the incoming provider's Adapter */
    ProviderEntry& incoming;       /**< the entry the steps fill in */
};

/**
 * @brief One named step of Swap prepare.
 *
 * A step that returns an error fails the Swap: the incoming provider is not published and
 * the Active provider keeps serving. The default sequence is `open -> check_responds`.
 */
struct PrepareStep {
    std::string_view name;                          /**< what insertPrepareStep() finds it by ("open") */
    expected<void, Status> (*run)(PrepareContext&); /**< the step; an error fails the Swap */
};

} // namespace detail

/**
 * @brief The sparse Surface's two Slots (sparse LP64, sparse ILP64) and the Swap that changes them.
 *
 * One process-wide instance serves the C API (instance()); private instances
 * serve tests. Reading a Slot's Active provider is one acquire load; a Swap
 * takes that Slot's mutex, prepares the incoming provider, and publishes it
 * with one release store (ADR 0009). The first use of a Slot freezes its
 * configuration and picks its provider (ADR 0007: the configured one, else
 * the reference provider; none, if `on_missing` or `sparse.on_missing` refuses
 * to replace a configured one that can't be used).
 *
 * @code
 * auto& slots = SparseSlots::instance();
 * if (slots.swap(config::IndexWidth::LP64, "mkl").has_value()) {
 *     const ProviderEntry* active = slots.active(config::IndexWidth::LP64); // "mkl"
 * }
 * @endcode
 */
class SparseSlots {
  public:
    /**
     * @brief A private table with its own Slots and its own configuration resolver (default
     *        options), for tests and embedding.
     *
     * The C API always goes through instance().
     */
    SparseSlots();
    /** @brief A private table whose own resolver uses `options`. */
    explicit SparseSlots(config::resolver_options options);
    /** @brief A private table resolving through `resolver`, which must outlive it. */
    explicit SparseSlots(config::resolver& resolver);
    /** @brief Clears the Active pointers; the retained entries go with the table, so no matrix created on it may outlive it. */
    ~SparseSlots();

    SparseSlots(const SparseSlots&) = delete;
    SparseSlots(SparseSlots&&) = delete;
    SparseSlots& operator=(const SparseSlots&) = delete;
    SparseSlots& operator=(SparseSlots&&) = delete;

    /**
     * @brief Process-wide table used by the C API, resolving through config::process_resolver().
     *
     * Never destroyed.
     */
    static SparseSlots& instance();

    /** @brief The configuration resolver this table resolves its Slots through. */
    config::resolver& resolver() { return resolver_; }

    /**
     * @brief Install the first-use hook (the eager load); instance() installs the process one.
     *
     * It runs once, at the first call that uses this table.
     */
    void setFirstUseHook(void (*hook)(void*), void* context);

    /**
     * @brief Make provider `name` selectable.
     *
     * InvalidConfig for an empty or reserved name ("reference"), a duplicate, or a factory without
     * `create`. "mkl" and "aocl" are built in.
     */
    expected<void, Status> registerAdapter(std::string_view name, const AdapterFactory& factory);

    /**
     * @brief Swap the Active provider of the Slot for `width` to provider `name`, opening
     *        `library_path` (default: the factory's).
     *
     * Prepares the incoming provider fully, then publishes it with one store. On failure the Active
     * provider is unchanged and the Status names the cause: InvalidConfig (unknown name),
     * LibraryNotFound, SymbolNotFound (the Adapter does not respond) or whatever an inserted step
     * returns. Concurrent Swaps on one width are serialised, last publish wins; the two widths are
     * independent. Matrices already created stay on their provider.
     *
     * An Application action by `who`: logged at Info with the caller and the
     * old and new provider, and, once published, recorded in the resolver as
     * an Application override of the Slot's provider, resolving the Slot.
     */
    expected<void, Status> swap(config::IndexWidth width, std::string_view name, std::string_view library_path = {},
                                const config::caller_info& who = {});

    /**
     * @brief Swap `width` to the provider `choice` names (a resolved provider identity), recording
     *        nothing.
     *
     * A word selects the Adapter registered under it; a path or `lib=` leaf is offered to each
     * registered Adapter in registration order, the first that responds being used. `auto` Swaps to
     * the reference provider: sparse takes no part in auto (ADR 0007).
     */
    expected<void, Status> swapTo(config::IndexWidth width, const config::provider_choice& choice, const config::caller_info& who = {});

    /**
     * @brief The entry a matrix of `width` created now binds to: the Active provider, running
     *        first-use resolution when the Slot has none (the Slot's resolved `provider`; the
     *        reference provider when none is configured or the configured one is unusable, with a
     *        Warning).
     *
     * Null when the configured provider is unusable and onMissing() refuses the reference provider:
     * the Slot then has no Active provider, the reason is logged once, and each later call tries again.
     */
    const ProviderEntry* active(config::IndexWidth width);

    /** @brief Why active() last found no provider for `width`: the setting, where it came from and the failure; empty when it did. */
    std::string whyNoProvider(config::IndexWidth width) const;

    /**
     * @brief What happens when a provider can't serve a matrix or an operation, or can't be used:
     *        the resolved `sparse.on_missing`, else `on_missing`.
     *
     * Applied at first use; one relaxed load.
     */
    [[nodiscard]] config::sparse_on_missing onMissing() const { return on_missing_.load(std::memory_order_relaxed); }

    /** @brief Read onMissing() from the resolver again, after an Application override of either field. */
    void refreshOnMissing();

    /** @brief The setting onMissing() came from, for messages: `on_missing=abort`, `sparse.on_missing=status`. */
    std::string onMissingText() const;

    /** @brief The name the configuration gives `width`'s Baseline provider, for messages; opens nothing. */
    std::string baselineName(config::IndexWidth width) const;

    /**
     * @brief The sparse Baseline provider's entry for `width`: where a matrix goes when the Active
     *        provider declines it.
     *
     * It is the Slot's resolved `baseline=`, prepared on first need and frozen with it; the
     * reference provider when none is configured, or when the configured one cannot be prepared (a
     * Warning). Never null.
     */
    const ProviderEntry& baseline(config::IndexWidth width);

    /**
     * @brief The built-in reference provider's entry for `width`: the floor under the Baseline
     *        provider, which accepts every matrix.
     *
     * Never null.
     */
    const ProviderEntry& reference(config::IndexWidth width) const { return *reference_[slotIndex(width)]; }

    /**
     * @brief Introspection of the Slot for `width`; does not run the default selection, so `active`
     *        is false before the first use.
     */
    SparseSlotInfo slotInfo(config::IndexWidth width) const;

    /**
     * @brief Deliver a requested thread count to each Slot's Active provider.
     *
     * Later publishes read the count themselves.
     */
    void applyNumThreads(int count);

    /** @brief Names of the prepare steps, in the order a Swap runs them. */
    std::vector<std::string_view> prepareSteps() const;

    /**
     * @brief Insert `step` into the prepare sequence right after the step named `after`.
     *
     * InvalidConfig when no step has that name. Serialised with Swaps on both widths.
     */
    expected<void, Status> insertPrepareStep(std::string_view after, const detail::PrepareStep& step);

    /**
     * @brief Unpublish both Slots and forget the resolved Baseline providers.
     *
     * Prepared providers stay retained (matrices hold them), so a later Swap back to one of them is
     * free.
     */
    void reset();

  private:
    /** @brief Index of @p width's Slot in slots_: 0 for LP64, 1 for ILP64. */
    static constexpr std::size_t slotIndex(config::IndexWidth width) { return width == config::IndexWidth::ILP64 ? 1 : 0; }

    /** @brief One width's Slot: its Active provider, and every provider ever prepared for it. */
    struct Slot {
        mutable LogDeferringMutex mtx;                        /**< serialises Swaps on this width */
        std::vector<std::unique_ptr<ProviderEntry>> retained; /**< every provider prepared here */
        std::atomic<const ProviderEntry*> active{nullptr};    /**< the Active provider; null before first use */
        std::atomic<const ProviderEntry*> baseline{nullptr};  /**< resolved `baseline=`; null until first needed */
        std::atomic<std::uint64_t> swaps{0};                  /**< publishes so far, for slotInfo() */
        std::string unavailable;                              /**< whyNoProvider(); guarded by mtx */
    };

    /** @brief The Slot of @p width. */
    Slot& slot(config::IndexWidth width) { return slots_[slotIndex(width)]; }
    /** @brief The Slot of @p width. */
    const Slot& slot(config::IndexWidth width) const { return slots_[slotIndex(width)]; }

    /** @brief The constructors' common body: @p shared when given, else an own resolver with @p options. */
    SparseSlots(config::resolver* shared, config::resolver_options options);

    /** @brief Run the first-use hook (configuration load) once, before the first Slot is read or swapped. */
    void ensureFirstUse();

    // Callers hold slot(width).mtx.
    /** @brief swap() with the Slot's mutex held: prepare, then publish, or leave the Active provider alone. */
    expected<void, Status> swapLocked(config::IndexWidth width, std::string_view name, std::string_view library_path,
                                      const config::caller_info& who);
    /** @brief What preparing a provider found: its entry, and whether it was already prepared (retained, or the reference provider). */
    struct Prepared {
        const ProviderEntry* entry; /**< the prepared provider; never null */
        bool reused;                /**< true when no prepare ran */
    };
    /** @brief Prepare (or find retained) provider `name`/`library_path` without publishing it. */
    expected<Prepared, Status> prepareLocked(config::IndexWidth width, std::string_view name, std::string_view library_path);
    /** @brief Prepare the provider a resolved identity names, without publishing it. */
    expected<const ProviderEntry*, Status> resolveChoiceLocked(config::IndexWidth width, const config::provider_choice& choice);
    /** @brief swapTo() with the Slot's mutex held. */
    expected<void, Status> swapToLocked(config::IndexWidth width, const config::provider_choice& choice, const config::caller_info& who);
    /** @brief Make @p entry the Active provider of @p s: one release store (the Swap's publish). */
    static void publishLocked(Slot& s, const ProviderEntry& entry);
    /**
     * @brief First use of a Slot: freeze its configuration and publish the configured provider.
     *
     * A provider that cannot be prepared is logged at Warning and the reference
     * provider serves, unless onMissing() refuses that: nothing is published then.
     * `auto` always gives the reference provider (sparse takes no part in `auto`).
     */
    void defaultSelectionLocked(config::IndexWidth width);

    std::unique_ptr<config::resolver> own_resolver_;
    config::resolver& resolver_;
    std::array<Slot, 2> slots_{};
    std::array<const ProviderEntry*, 2> reference_{};
    std::vector<detail::PrepareStep> steps_; /**< guarded by both Slot mutexes for writes */

    mutable LogDeferringMutex factories_mtx_;
    std::unordered_map<std::string, AdapterFactory> factories_;
    std::vector<std::string> factory_order_; /**< registration order; guarded by factories_mtx_ */

    LogDeferringMutex first_use_mtx_;
    std::atomic<bool> first_use_done_{false};
    std::atomic<config::sparse_on_missing> on_missing_{config::sparse_on_missing::baseline}; /**< written under first_use_mtx_ */
    void (*first_use_hook_)(void*){nullptr};                                                 /**< guarded by first_use_mtx_ */
    void* first_use_context_{nullptr};
};

} // namespace blasius::sparse

#endif // BLASIUS_SPARSE_SPARSE_SLOTS_HPP
