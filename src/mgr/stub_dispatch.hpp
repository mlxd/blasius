// SPDX-License-Identifier: Apache-2.0
/**
 * @file stub_dispatch.hpp
 * @brief Shared definition of the generated stub surfaces (cblas_stubs.cpp,
 *        lapacke_stubs.cpp). They are strong and export only prefixed names
 *        (`blasius_cblas_*`, `blasius_LAPACKE_*`, ADR 0002).
 *
 * A stub call is one acquire load of the Slot's Active provider table,
 * one indexed load of the routine's entry, and one indirect call, preceded by the thread-count
 * hook: one acquire load of the generation and a compare with this thread's copy (thread_control.hpp). Only
 * a null table (no provider yet) or a null entry (first use of that
 * routine on that provider) leaves the hot path.
 */
#ifndef BLASIUS_MGR_STUB_DISPATCH_HPP
#define BLASIUS_MGR_STUB_DISPATCH_HPP
#include <cstddef>
#include <cstdint>

#include "blasius/blasius_export.h"
#include "compiler.hpp"
#include "dispatch_table.hpp"

namespace blasius::detail {

/**
 * @brief The type a stub converts its provider's result through.
 *
 * Only an LP64 routine that returns CBLAS_INDEX (`size_t`, the `cblas_i?amax` family) is narrowed:
 * a 32-bit-index provider may leave garbage in the upper half of the return register, so the stub
 * keeps the low 32 bits. ILP64 results and every other return type pass through unchanged. For
 * `void` the conversion is a no-op, so one expression serves every stub.
 */
template <typename R, config::IndexWidth W>
struct StubResult {
    using type = R;
};
template <>
struct StubResult<std::size_t, config::IndexWidth::LP64> {
    using type = std::uint32_t;
};

/** @brief A provider's routine, called through the stub's signature `Sig` (a function type). */
template <class Sig>
struct ProviderFn;

/**
 * @brief A provider's routine, called through the stub's signature: the one call a stub makes
 *        into a provider.
 *
 * A stub's ILP64 index is `std::int64_t` (the public header's default `blasius_int64`),
 * and every provider spells its own: `long long` (MKL's `MKL_INT`, BLASius's test
 * fakes), `int64_t`, a typedef of its own. They have the same representation and calling
 * convention but are distinct function types, so Clang's function-type check (UBSan `function`)
 * reports the call whenever the provider was itself built with the check. A stub cannot know the
 * provider's spelling, so the check is off for this call only, as for the composite entries
 * (lapacke_composite.cpp) and the CBLAS Adapter's Fortran calls (FortranFn).
 *
 * The attribute sits here and not on the stub because `no_sanitize("function")` on a function
 * also drops the type hash in front of it: a Consumer's pointer call to the stub would then go
 * unchecked, and a stub defined with the wrong type would go unseen.
 *
 * One instantiation per stub signature: on lapacke_stubs.cpp that costs about a third more
 * compiler memory and time, much less than templating stubTarget() would.
 *
 * @tparam R The routine's result type.
 * @tparam A The routine's parameter types, as the stub declares them.
 */
template <class R, class... A>
struct ProviderFn<R(A...)> {
    R (*fn)(A...); /**< The provider's routine, as the stub's signature. */

    /** @brief Calls the routine. @param args The stub's arguments. @return What it returned. */
    BLASIUS_NO_SANITIZE_FUNCTION R operator()(A... args) const { return fn(args...); }
};

/**
 * @brief Entry point to call for `routine` on the process-wide Slot for `width`.
 *
 * Untyped, not a template on the signature, on purpose: the stub surfaces expand to ~5200
 * functions, and a per-signature template triples the compiler's peak
 * memory on lapacke_stubs.cpp. The stub casts, exactly as
 * DispatchTable::get() does.
 *
 * Both loads are acquire: the table's publish (a release store at the end of
 * Swap prepare) and each entry's fill (a CAS) make what they point to
 * visible. On x86 these are plain loads.
 *
 * @tparam Routine DenseRoutine, or FortranRoutine for a Fortran entry point (fortran_stubs.cpp).
 */
template <class Routine>
inline void* stubTarget(config::IndexWidth width, Routine routine) {
    // The generation first, then the table: a publish stores the table before it bumps, so a thread
    // that read the old generation and the new table is at most one call stale (thread_control.hpp).
    const std::uint64_t generation = g_thread_generation.load(std::memory_order_acquire);
    SymbolTable* table = g_active_tables.dense[slotIndex(width)].load(std::memory_order_acquire);
    if (table != nullptr) [[likely]] {
        if (t_thread_generation[slotIndex(width)] != generation) [[unlikely]] { syncThreadCount(width, *table, generation); }
        if (void* fn = entryOf(*table, routine).load(std::memory_order_acquire)) [[likely]] { return fn; }
    }
    return resolveStubSlow(width, routine);
}

} // namespace blasius::detail

/**
 * @brief Exported stub name for a routine's canonical base name, per width.
 *
 * Every stub surface takes its names from these two macros and nowhere else; the header
 * (include/blasius/blasius.h) builds the same spelling for its declarations, and cmake/blasius.map
 * / blasius.exp export `blasius_*` only.
 */
#define BLASIUS_LP64_STUB_NAME(base)  blasius_##base
#define BLASIUS_ILP64_STUB_NAME(base) blasius_##base##_64

/**
 * @brief One stub: exported (strong) as `stub_name`, dispatching routine `base` on the `width`
 *        (LP64 or ILP64) Slot.
 */
// NOLINTBEGIN(bugprone-macro-parentheses): the arguments are a type, a parameter list and enumerator names, which cannot be parenthesised
#define BLASIUS_DEFINE_STUB(ret, stub_name, base, params, args, width)                                                           \
    BLASIUS_API ret stub_name params {                                                                                           \
        using Sig = ret params;                                                                                                  \
        using Narrow = ::blasius::detail::StubResult<ret, ::blasius::config::IndexWidth::width>::type;                           \
        return static_cast<ret>(static_cast<Narrow>(::blasius::detail::ProviderFn<Sig>{reinterpret_cast<Sig*>(                   \
            ::blasius::detail::stubTarget(::blasius::config::IndexWidth::width, ::blasius::detail::DenseRoutine::base))} args)); \
    }
// NOLINTEND(bugprone-macro-parentheses)

#endif // BLASIUS_MGR_STUB_DISPATCH_HPP
