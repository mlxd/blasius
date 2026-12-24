// SPDX-License-Identifier: Apache-2.0
/**
 * @file lapacke_route.hpp
 * @brief The seam between dispatch and the Adapters, LAPACKE and CBLAS
 *        (ADR 0012).
 *
 * A provider whose `lapacke` or `cblas` field is `auto` or `adapter` gets a
 * Fortran symbol table at Swap prepare; one table per (provider, width) serves both
 * Adapters, and one per-thread binding carries it to either. A routine of that
 * Surface the provider cannot serve natively (or, under `adapter`, any routine of
 * it) but whose Fortran routines it has is filled with the routine's **composite
 * entry** instead of a Gap. The seam is Surface-blind: each function takes a
 * DenseRoutine, which names its Surface, and picks the LAPACKE or the CBLAS Adapter
 * itself.
 *
 * A composite entry has the stub's signature. It reads the width's
 * active table pointer **once** and runs the whole call on that
 * table's provider: when that provider serves the routine through the
 * Adapter, the entry binds the provider's Fortran table to the calling
 * thread (a `thread_local`, set only here) and calls the Adapter, so a
 * workspace query and the compute it sizes can never land on two
 * providers; otherwise it calls that table's own entry (native, or a
 * Gap). A call through a composite entry therefore *starts* at entry
 * into the composite: one racing a publish may run entirely on the new
 * provider. Stubs for routines not served by the Adapter are unchanged:
 * no thread-local, no extra branch.
 *
 * Two implementations: lapacke_composite.cpp when the Adapter is built
 * (BLASIUS_FORTRAN_ADAPTERS), lapacke_route_none.cpp otherwise, where
 * every answer is "no Adapter" and `auto` behaves as `native`.
 */
#ifndef BLASIUS_MGR_LAPACKE_ROUTE_HPP
#define BLASIUS_MGR_LAPACKE_ROUTE_HPP
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "fortran_mangling.hpp"
#include "provider_config.hpp"
#include "routine_index.hpp"

namespace blasius::lapacke_adapter {
class FortranTable;
} // namespace blasius::lapacke_adapter

namespace blasius::detail {

/**
 * @brief Frees a FortranTable where its type is complete (the Adapter's
 *        translation units), so this header need not include it.
 */
struct FortranTableDeleter {
    /**
     * @brief Delete the table.
     * @param table The table; may be null.
     */
    void operator()(lapacke_adapter::FortranTable* table) const noexcept;
};

/** @brief A provider's Fortran symbol table at one width, owned by its SymbolTable. */
using FortranTablePtr = std::unique_ptr<lapacke_adapter::FortranTable, FortranTableDeleter>;

/** @brief Whether this build carries the LAPACKE Adapter. */
bool adapterBuilt() noexcept;

/**
 * @brief A Fortran symbol table resolving names under `mangling` through `lookup` (dlsym on the
 *        provider), lazily, for a provider whose Fortran functions return under `returns`.
 *
 * Null when this build has no Adapter.
 */
FortranTablePtr makeFortranTable(config::IndexWidth width, const config::FortranMangling& mangling, config::FortranReturns returns,
                                 std::function<void*(const char*)> lookup);

/** @brief Whether the provider behind `table` has the Fortran routine `base` ("dgetrf"). */
bool hasFortranRoutine(const lapacke_adapter::FortranTable& table, std::string_view base);

/**
 * @brief Adapter-or-Gap check: the Adapter of the routine's Surface builds `routine` and the
 *        provider behind `table` has every Fortran routine it reaches.
 */
bool adapterServes(const lapacke_adapter::FortranTable& table, DenseRoutine routine);

/**
 * @brief The composite entry of `routine` (either Surface) at `width`; null when this build has no
 *        Adapter or the Adapter does not build the routine.
 */
void* compositeEntry(config::IndexWidth width, DenseRoutine routine);

/**
 * @brief Pinned Adapter entries (ADR 0005).
 *
 * A spec or named lookup of a routine whose answer is the composite entry returns a
 * **pinned entry** instead: a pre-compiled entry for one (slot, routine,
 * width) that binds its slot's Fortran table to the calling thread and calls
 * the Adapter, whatever is Active. A slot holds the entries of both Surfaces, so a
 * provider's LAPACKE and CBLAS lookups share one slot. Each width has a pool of
 * adapterPinSlots() slots. A slot is assigned on the first such lookup of a
 * provider identity, (resolved library path, Fortran Symbol mangling,
 * Fortran return convention, width), and keeps the first Fortran table prepared for it for the process
 * lifetime, so a later lookup of that identity returns the same pointer.
 * The slot table has room for adapterPinSlotCapacity() (64) slots per width;
 * the compiled-in ones take slots 0...adapterPinSlots()-1 (lapacke_pinned.hpp).
 */

/**
 * @brief Compiled-in slots per width (BLASIUS_ADAPTER_PIN_SLOTS); 0 when this build has no Adapter.
 */
int adapterPinSlots() noexcept;

/**
 * @brief Slots per width the slot table has room for: 64, the run-time cap; 0 when this build has
 *        no Adapter.
 */
int adapterPinSlotCapacity() noexcept;

/**
 * @brief What pinnedEntry() found: the entry, or null with the number of slots that may be assigned
 *        at the width (all taken by other identities).
 */
struct PinnedLookup {
    void* fn{nullptr};
    int limit{0};
};

/**
 * @brief The pinned entry of `routine` (LAPACKE or CBLAS) for the provider behind `table`, whose resolved
 *        library path is `path`, assigning a slot to the identity if it has none (thread-safe).
 *
 * Null when every slot is taken by another identity, or the pool has no slots.
 */
PinnedLookup pinnedEntry(const lapacke_adapter::FortranTable& table, const std::string& path, DenseRoutine routine);

/**
 * @brief The Adapter's own entry for `routine` (either Surface) at `width`, to be called only inside
 *        a lapacke_adapter::BoundTable; null where the Adapter does not build the routine, or this
 *        build has no Adapter.
 */
void* adapterEntry(config::IndexWidth width, DenseRoutine routine);

/**
 * @brief Free the slots that keep `table`, which is about to be destroyed.
 *
 * Only a private DispatchTable (tests) ever frees a table; a pointer looked up through it is dead
 * with it.
 */
void releasePinned(const lapacke_adapter::FortranTable& table) noexcept;

/**
 * @brief Slots assigned so far at `width`, a run-time count that never waits on a lookup
 *        (blasius_get_build_info); 0 when this build has no Adapter.
 */
int adapterPinSlotsUsed(config::IndexWidth width) noexcept;

/**
 * @brief Test hook: a cap below adapterPinSlots() on the slots that may be assigned (-1 lifts it),
 *        to fill the pool with few providers.
 */
void setAdapterPinLimit(int limit);

/**
 * @brief Test hook: the most slots the table may hold, compiled-in and registered together (-1 lifts it, to the real
 *        cap of 64), to reach the cap with few pin libraries.
 */
void setAdapterPinCap(int cap);

/** @brief Test hook: behave as a static libblasius, which ignores `adapter_pin_libs` with one Warning. */
void setAdapterPinLibsIgnored(bool ignored);

/**
 * @brief The hash of the generated CBLAS and LAPACKE tables this build's pinned entries were expanded
 *        from; a pin library must report the same.
 */
const char* adapterPinTableHash() noexcept;

/**
 * @brief The Adapter's NaN-check flag.
 *
 * Unset, it follows netlib: on, unless LAPACKE_NANCHECK=0.
 */
bool adapterNancheck();
/** @brief Set the Adapter's NaN-check flag (the `nancheck` field is set). */
void setAdapterNancheck(bool on);

/**
 * @brief LAPACKE routines BLASius serves itself instead of dispatching: the NaN-check pair, which
 *        reads and writes the `nancheck` field.
 */
constexpr bool servedByBlasius(DenseRoutine routine) {
    return routine == DenseRoutine::LAPACKE_set_nancheck || routine == DenseRoutine::LAPACKE_get_nancheck;
}

} // namespace blasius::detail

#endif // BLASIUS_MGR_LAPACKE_ROUTE_HPP
