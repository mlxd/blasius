// SPDX-License-Identifier: Apache-2.0
/**
 * @file lapacke_composite.cpp
 * @brief The Adapter route seam (lapacke_route.hpp) over the built Adapters
 *        (LAPACKE and CBLAS), and the composite entries: one per routine
 *        and width of either Surface, a class template over the generated
 *        signatures (generated/dense_signatures.hpp).
 *
 * Compiled only when the Adapter is built (BLASIUS_FORTRAN_ADAPTERS);
 * lapacke_route_none.cpp stands in otherwise.
 */
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

#include "blasius/blasius_types.h"
#include "cblas_adapter.hpp"
#include "compiler.hpp"
#include "dispatch_table.hpp"
#include "generated/dense_signatures.hpp"
#include "lapacke_adapter.hpp"
#include "lapacke_route.hpp"

namespace blasius::detail {

namespace lpk = blasius::lapacke_adapter;
namespace cbl = blasius::cblas_adapter;

void FortranTableDeleter::operator()(lpk::FortranTable* table) const noexcept { delete table; }

bool adapterBuilt() noexcept { return true; }

FortranTablePtr makeFortranTable(config::IndexWidth width, const config::FortranMangling& mangling, config::FortranReturns returns,
                                 std::function<void*(const char*)> lookup) {
    return FortranTablePtr{new lpk::FortranTable(width, mangling, std::move(lookup), returns)};
}

bool hasFortranRoutine(const lpk::FortranTable& table, std::string_view base) { return table.routine(base) != nullptr; }

bool adapterServes(const lpk::FortranTable& table, DenseRoutine routine) {
    return onCblasSurface(routine) ? cbl::available(table, routineName(routine)) : lpk::available(table, routineName(routine));
}

bool adapterNancheck() { return lpk::nancheck(); }

void setAdapterNancheck(bool on) { lpk::setNancheck(on); }

namespace {

using Entries = std::array<void*, kDenseRoutineCount>;

/**
 * @brief The Adapter's own entry for each routine, per width (slotIndex), indexed by DenseRoutine;
 *        null where the Adapter does not build the routine.
 */
const std::array<Entries, 2>& adapterEntries() {
    static const auto entries = [] {
        std::array<Entries, 2> e{};
        for (std::size_t i = 0; i < kDenseRoutineCount; ++i) {
            const auto routine = static_cast<DenseRoutine>(i);
            const char* name = routineName(routine);
            const bool cblas = onCblasSurface(routine);
            e[0][i] =
                reinterpret_cast<void*>(cblas ? cbl::entry(config::IndexWidth::LP64, name) : lpk::entry(config::IndexWidth::LP64, name));
            e[1][i] =
                reinterpret_cast<void*>(cblas ? cbl::entry(config::IndexWidth::ILP64, name) : lpk::entry(config::IndexWidth::ILP64, name));
        }
        return e;
    }();
    return entries;
}

/**
 * @brief The body of every composite entry.
 *
 * Reads the width's active table once and returns what to call: that table's own entry for
 * `routine` (native, or a Gap's Baseline pointer), or, when that entry is this composite (`self`),
 * the Adapter, with the table's Fortran symbol table bound to this thread in `bound` for the whole
 * call.
 */
void* compositeTarget(config::IndexWidth width, DenseRoutine routine, const void* self, std::optional<lpk::BoundTable>& bound) {
    SymbolTable* table = g_active_tables.dense[slotIndex(width)].load(std::memory_order_acquire);
    void* fn = table != nullptr ? table->entries[static_cast<std::size_t>(routine)].load(std::memory_order_acquire) : nullptr;
    if (fn == nullptr) { fn = fillCompositeSlow(table, width, routine); }
    if (fn != self) { return fn; }
    // The entry is a composite only where the table has a Fortran table.
    bound.emplace(*table->fortran);
    return adapterEntries()[slotIndex(width)][static_cast<std::size_t>(routine)];
}

} // namespace

void* adapterEntry(config::IndexWidth width, DenseRoutine routine) {
    return adapterEntries()[slotIndex(width)][static_cast<std::size_t>(routine)];
}

/**
 * @brief The composite (and a pinned entry, lapacke_pinned.cpp) calls the Adapter through the
 *        stub's signature, whose ILP64 index is `std::int64_t`, while the CBLAS
 *        Adapter's is `long long` and a COMPLEX value is a struct of each side's own: distinct
 *        types with the same representation and calling convention, as for every provider a stub
 *        calls (ProviderFn, stub_dispatch.hpp).
 *
 * Clang's function-type check (UBSan `function`) sees only this call, because the Adapter is the
 * one target compiled with it, so it is switched off here.
 */

namespace {

/**
 * @brief The composite entry of routine `R` at width `W`: `entry` has the stub's signature
 *        (`SignatureAt<R, W>`, generated/dense_signatures.hpp), so a Consumer calls it as it calls
 *        the stub.
 *
 * One class per (routine, width) gives each entry its own address, which compositeTarget compares
 * with the table's entry to tell a composite from a native or Baseline pointer. The class sits in
 * the unnamed namespace, so `entry` has internal linkage, as the stubs' composites always had.
 *
 * @tparam R  The routine.
 * @tparam W  The index width.
 * @tparam Fn The routine's C function type at `W`, split into `Ret(P...)` by the specialization.
 */
template <DenseRoutine R, config::IndexWidth W, class Fn = SignatureAt<R, W>>
struct Composite;

template <DenseRoutine R, config::IndexWidth W, class Ret, class... P>
struct Composite<R, W, Ret(P...)> {
    /** @brief Call what the width's active table holds for `R`, or the Adapter (compositeTarget). */
    BLASIUS_NO_SANITIZE_FUNCTION static Ret entry(P... p) {
        std::optional<lpk::BoundTable> bound;
        return reinterpret_cast<Ret (*)(P...)>(compositeTarget(W, R, reinterpret_cast<const void*>(&entry), bound))(p...);
    }
};

/**
 * @brief Every composite entry, per width (slotIndex), indexed by DenseRoutine.
 *
 * One store per (routine, width), all in the initializer itself: with every store visible there,
 * Clang folds the table into initialized data and GCC fills it in place, as when the entries were
 * an X-macro. Filling it in a separate function costs Clang 73 KB of run-time stores.
 * The stores go into a dummy array rather than a comma fold, whose
 * nesting over every routine exceeds Clang's bracket depth.
 */
const std::array<Entries, 2>& composites() {
    static const auto table = []<std::size_t... I>(std::index_sequence<I...> /*routines*/) {
        std::array<Entries, 2> c{};
        [[maybe_unused]] const int lp64[] = {
            (c[0][I] = reinterpret_cast<void*>(&Composite<static_cast<DenseRoutine>(I), config::IndexWidth::LP64>::entry), 0)...};
        [[maybe_unused]] const int ilp64[] = {
            (c[1][I] = reinterpret_cast<void*>(&Composite<static_cast<DenseRoutine>(I), config::IndexWidth::ILP64>::entry), 0)...};
        return c;
    }(std::make_index_sequence<kDenseRoutineCount>{});
    return table;
}

} // namespace

void* compositeEntry(config::IndexWidth width, DenseRoutine routine) {
    const auto w = slotIndex(width);
    const auto r = static_cast<std::size_t>(routine);
    return adapterEntries()[w][r] != nullptr ? composites()[w][r] : nullptr;
}

} // namespace blasius::detail
