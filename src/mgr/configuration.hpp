// SPDX-License-Identifier: Apache-2.0
/**
 * @file configuration.hpp
 * @brief Configuration wired to dispatch: requests in the two programmatic
 *        tiers (ADR 0004) that reach the Slots, and the eager load.
 *
 * The resolver (config/resolver.hpp) records requests and answers what
 * each Slot resolves to; DispatchTable and SparseSlots resolve each
 * Slot through it at first use. This module adds what neither does on
 * its own:
 *
 *   - An Application override of a Slot's `provider` after the Slot
 *     resolved **is** a Swap, on the same prepare-then-publish path and
 *     with the same statuses. The Swap runs first and the request is
 *     recorded only when it publishes, so a failed Swap leaves both
 *     the Active provider and the configuration as they were.
 *   - An Application override of any other field after resolution
 *     applies from then on (`baseline`: the next Gap opens the new one;
 *     `on_missing`, `sparse.on_missing`, `fortran.unserved`, `threads`, `log` at once; `load = eager`: the eager
 *     load runs now).
 *   - A Consumer default after resolution never Swaps: the resolver
 *     returns already_resolved.
 *   - `load = eager`: at the first BLASius call (never in a
 *     constructor), every configured Slot (one whose `provider` or
 *     `baseline` some source states) has its Active provider and its
 *     Baseline provider opened. A failure Warns and falls back as the
 *     lazy path would.
 *
 * This is the wiring only; the C ABI, C++ wrapper and Python spellings are
 * layered over it elsewhere.
 */
#ifndef BLASIUS_MGR_CONFIGURATION_HPP
#define BLASIUS_MGR_CONFIGURATION_HPP
#include <atomic>
#include <cstdint>
#include <string_view>
#include <vector>

#include "dispatch_table.hpp"
#include "resolver.hpp"
#include "sparse_slots.hpp"

namespace blasius {

/** @brief Outcome of a provider request. */
struct ProviderRequestResult {
    /**
     * @brief The resolver's status for the request (ok, shadowed, already_resolved, bad_value,
     *        ...). ok when an Application override Swapped.
     */
    status code{status::ok};
    /** @brief Whether a Swap was attempted (an Application override of a resolved Slot). */
    bool swap_attempted{false};
    /**
     * @brief The Swap's status: Ok, SwappedWithBypass (on an `all` request, when either width found
     *        a Bypass), or the error that kept the old provider.
     *
     * Ok when no Swap was attempted.
     */
    Status swap{Status::Ok};
};

/** @brief One configured Slot's outcome of an eager load. */
struct SlotLoad {
    config::slot slot{config::slot::dense_lp64};
    /**
     * @brief Ok when the Slot has an Active provider and a Baseline provider open; otherwise why
     *        not: the configured provider's failure (LibraryNotFound, a refusal, ...) when the load
     *        resolved the Slot and that provider could not be used, so the Slot fell back;
     *        NoProvider when nothing could be loaded; LibraryNotFound when no Baseline provider
     *        could be opened, or the load opened it and the configured one could not be used.
     */
    Status status{Status::Ok};
};

/**
 * @brief The configuration front end every BLASius-owned setter goes through:
 *        records a request in its tier and applies it to dispatch.
 *
 * The resolver (src/config) decides what wins among the four sources
 * (ADR 0004); this class connects that decision to the dense DispatchTable
 * and the sparse Slots, so that a request after resolution takes effect: a
 * `provider` Application override becomes a Swap, a live field is pushed at
 * once. It also installs the first-use hook that runs the eager load.
 *
 * Thread-safe: every request may come from any thread.
 */
class Configuration {
  public:
    /**
     * @brief Requests through `resolver` reach `dense` and `sparse`, which must resolve through the
     *        same resolver.
     *
     * Installs the first-use hook (the eager load) in both. All three must outlive this object.
     */
    Configuration(config::resolver& resolver, DispatchTable& dense, sparse::SparseSlots& sparse);

    ~Configuration() = default;
    Configuration(const Configuration&) = delete;
    Configuration& operator=(const Configuration&) = delete;
    Configuration(Configuration&&) = delete;
    Configuration& operator=(Configuration&&) = delete;

    /**
     * @brief The process's: config::process_resolver(), DispatchTable::instance() and
     *        SparseSlots::instance().
     *
     * Never destroyed.
     */
    static Configuration& instance();

    /** @brief The resolver requests are recorded in. */
    config::resolver& resolver() { return resolver_; }

    /**
     * @name Requests, in tier `t`, from `who`.
     * @{
     */
    ProviderRequestResult provider(config::tier t, config::slot s, const provider_spec& spec, const config::caller_info& who = {});
    config::outcome baseline(config::tier t, config::slot s, const provider_spec& spec, const config::caller_info& who = {});
    config::outcome onMissing(config::tier t, config::on_missing v, const config::caller_info& who = {});
    /** @brief `sparse.on_missing`, which overrides `on_missing` for sparse. */
    config::outcome sparseOnMissing(config::tier t, config::sparse_on_missing v, const config::caller_info& who = {});
    /**
     * @brief `fortran.unserved`. As `on_missing`, an Application override after resolution leaves
     *        the symbol-table entries already filled as they are.
     */
    config::outcome fortranUnserved(config::tier t, config::fortran_unserved v, const config::caller_info& who = {});
    config::outcome threads(config::tier t, std::int64_t n, const config::caller_info& who = {});
    config::outcome log(config::tier t, std::string_view v, const config::caller_info& who = {});
    config::outcome load(config::tier t, config::load_mode v, const config::caller_info& who = {});
    /**
     * @brief `nancheck`. An Application override applies at once, before or after resolution:
     *        LAPACKE_set_nancheck is the LAPACKE spec's imperative setter, and its callers expect
     *        it to take effect.
     */
    config::outcome nancheck(config::tier t, config::nancheck v, const config::caller_info& who = {});
    /**
     * @brief `preload` (the `preload` source's meaning when a Slot selects it).
     *
     * An Application override after resolution applies from the next Swap to the source on; asking
     * for a source this build did not compile in Warns, naming BLASIUS_PRELOAD_SOURCES (before
     * resolution, first use does).
     */
    config::outcome preload(config::tier t, unsigned flags, const config::caller_info& who = {});
    /**
     * @}
     */

    /**
     * @brief The effective NaN check: the `nancheck` field when some source sets it, else the
     *        Adapter's netlib default (on unless LAPACKE_NANCHECK=0), which is what an unset field
     *        leaves every netlib-derived LAPACKE doing.
     */
    bool nancheckEffective();

    /**
     * @brief First use of either table: the process-wide fields, then, under `load = eager`, the
     *        eager load.
     *
     * Runs once; the tables call it.
     */
    void firstUse();

    /**
     * @brief Open the Active and Baseline providers of every configured Slot now; a failure Warns
     *        and falls back as the lazy path would (`load = eager`).
     */
    void eagerLoad();

    /**
     * @brief The Slots eagerLoad() opens: those whose `provider` or `baseline` some source states,
     *        in the order dense LP64, dense ILP64, sparse LP64, sparse ILP64.
     *
     * Reads the sources on first use; resolves nothing.
     */
    std::vector<config::slot> configuredSlots();

    /**
     * @brief Open the Active and Baseline providers of `slots` now (resolving each Slot that has
     *        not resolved, with the lazy path's fallbacks), and report each one (blasius_load_all).
     */
    std::vector<SlotLoad> load(const std::vector<config::slot>& slots);

  private:
    config::resolver& resolver_;
    DispatchTable& dense_;
    sparse::SparseSlots& sparse_;
    std::atomic<bool> started_{false};
};

namespace detail {

/**
 * @brief LAPACKE_set_nancheck / LAPACKE_set_nancheck_64 (lapacke_stubs.cpp): an Application
 *        override of `nancheck` from the object holding `return_address`, applied at once.
 */
void lapackeSetNancheck(int flag, const void* return_address);
/** @brief LAPACKE_get_nancheck / LAPACKE_get_nancheck_64: the effective value, 1 or 0. */
int lapackeGetNancheck();

} // namespace detail

} // namespace blasius

#endif // BLASIUS_MGR_CONFIGURATION_HPP
