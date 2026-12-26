// SPDX-License-Identifier: Apache-2.0
/**
 * @file lapacke_pinned_slot.hpp
 * @brief The pinned Adapter entries of one slot (lapacke_pinned.hpp,
 *        ADR 0005): one entry per (routine, width) of both
 *        Surfaces, a class template over the generated signatures
 *        (generated/dense_signatures.hpp) and the slot.
 *        An entry binds its slot's Fortran table to the calling thread and
 *        calls the Adapter: no Active table is read, and no thread-count
 *        re-apply runs, as for any other looked-up pointer.
 *
 * Included only by the generated translation unit of each compiled-in
 * slot, lapacke_pinned_slot_<N>.cpp (src/mgr/CMakeLists.txt), which
 * explicitly instantiates pinnedSlotEntries<N>. One slot per
 * translation unit keeps each compile's memory flat in
 * BLASIUS_ADAPTER_PIN_SLOTS and lets the slots build in parallel.
 *
 * A runtime pin library (pin_library.cpp) includes it too and instantiates
 * pinnedSlotEntries<kDynamicSlot>: the same source, except that the slot number is not a constant
 * but is given by libblasius when it loads the library, and the entries reach libblasius through
 * the blasius_pin_host it lends (pin_library_abi.hpp) instead of by symbol.
 */
#ifndef BLASIUS_MGR_LAPACKE_PINNED_SLOT_HPP
#define BLASIUS_MGR_LAPACKE_PINNED_SLOT_HPP
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "blasius/blasius_types.h"
#include "compiler.hpp"
#include "generated/dense_signatures.hpp"
#include "lapacke_adapter.hpp"
#include "lapacke_pinned.hpp"
#include "pin_library_abi.hpp"

namespace blasius::detail {

namespace pinned {

namespace lpk = blasius::lapacke_adapter;

constexpr config::IndexWidth widthAt(std::size_t w) { return w == 0 ? config::IndexWidth::LP64 : config::IndexWidth::ILP64; }

/**
 * @brief What a runtime pin library holds of libblasius: the host it lends and the slot it assigned,
 *        both set once by the library's `attach`, before any entry is handed out.
 */
struct DynamicBinding {
    std::atomic<const blasius_pin_host*> host{nullptr};
    std::atomic<std::size_t> slot{0};
};

/** @brief The binding of this pin library (one slot per library). */
inline DynamicBinding g_dynamic{};

/**
 * @brief The binding of one call through a pinned entry: a lapacke_adapter::BoundTable held in
 *        registers.
 *
 * Its address is never taken, so an entry needs no stack guard, and entries are noexcept (the
 * Adapter is C), so none needs an unwind path.
 *
 * @tparam Slot The compiled-in slot, or kDynamicSlot in a runtime pin library, where the slot and
 *              the calls into libblasius come from g_dynamic.
 */
template <std::size_t Slot>
class PinnedCall {
  public:
    /**
     * @brief Enter a pinned call: bind the slot's provider table to this thread.
     * @param w       The width index.
     * @param routine The routine called.
     */
    PinnedCall(std::size_t w, DenseRoutine routine) noexcept : w_{w} {
        if constexpr (Slot == kDynamicSlot) {
            const auto target = g_dynamic.host.load(std::memory_order_acquire)
                                    ->enter(w, g_dynamic.slot.load(std::memory_order_relaxed), static_cast<std::size_t>(routine));
            fn_ = target.fn;
            previous_ = target.previous;
        } else {
            const auto target = pinEnter(w, Slot, routine);
            fn_ = target.fn;
            previous_ = target.previous;
        }
    }
    /** @brief Restore the thread's previous table: the call is over. */
    ~PinnedCall() {
        if constexpr (Slot == kDynamicSlot) {
            g_dynamic.host.load(std::memory_order_acquire)->leave(w_, previous_);
        } else {
            lpk::restoreTable(widthAt(w_), static_cast<const lpk::FortranTable*>(previous_));
        }
    }
    PinnedCall(const PinnedCall&) = delete;
    PinnedCall(PinnedCall&&) = delete;
    PinnedCall& operator=(const PinnedCall&) = delete;
    PinnedCall& operator=(PinnedCall&&) = delete;
    /** @brief The entry point to call. */
    [[nodiscard]] void* fn() const noexcept { return fn_; }

  private:
    std::size_t w_;
    void* fn_;
    const void* previous_;
};

/**
 * @brief The pinned entry of routine `R` at width index `W` in slot `Slot`: `entry` has the stub's
 *        signature (`SignatureAt`, generated/dense_signatures.hpp).
 *
 * As for the composite (lapacke_composite.cpp), the Adapter is called through the stub's signature,
 * so Clang's function-type check is off here.
 *
 * @tparam R    The routine.
 * @tparam W    The width index (slotIndex).
 * @tparam Slot The compiled-in slot, or kDynamicSlot in a runtime pin library.
 * @tparam Fn   The routine's C function type at `W`, split into `Ret(P...)` by the specialization.
 */
template <DenseRoutine R, std::size_t W, std::size_t Slot, class Fn = SignatureAt<R, widthAt(W)>>
struct Pinned;

template <DenseRoutine R, std::size_t W, std::size_t Slot, class Ret, class... P>
struct Pinned<R, W, Slot, Ret(P...)> {
    /** @brief Bind the slot's table to this thread for the call and call the Adapter. */
    BLASIUS_NO_SANITIZE_FUNCTION static Ret entry(P... p) noexcept {
        const PinnedCall<Slot> call{W, R};
        return reinterpret_cast<Ret (*)(P...)>(call.fn())(p...);
    }
};

/**
 * @brief Slot `Slot`'s entries, one store per (routine, width) in one function, run once.
 *
 * A class template, partially specialized on the routines' index sequence, so that `fill` is one
 * pack expansion over every routine and still takes the table only: with the index sequence as a
 * second parameter, GCC clones `fill` and changes its caller's code. The stores
 * go into a dummy array because a comma fold that long exceeds Clang's bracket depth. Sanitizer instrumentation of a function this size
 * is superlinear in it, and finds nothing in plain stores to a fresh heap table, so it is off for
 * this function only, which is also kept out of line.
 *
 * @tparam Slot     The compiled-in slot, or kDynamicSlot in a runtime pin library.
 * @tparam Routines Every routine's index, std::make_index_sequence<kDenseRoutineCount>.
 */
template <std::size_t Slot, class Routines = std::make_index_sequence<kDenseRoutineCount>>
struct Fill;

template <std::size_t Slot, std::size_t... I>
struct Fill<Slot, std::index_sequence<I...>> {
    /** @brief Store every routine's pinned entry, at both widths, in `t`. */
    [[gnu::noinline, gnu::cold]] __attribute__((no_sanitize("address", "undefined"))) static void fill(PinnedSlotEntries& t) {
        [[maybe_unused]] const int stores[] = {(t[0][I] = reinterpret_cast<void*>(&Pinned<static_cast<DenseRoutine>(I), 0, Slot>::entry),
                                                t[1][I] = reinterpret_cast<void*>(&Pinned<static_cast<DenseRoutine>(I), 1, Slot>::entry),
                                                0)...};
    }
};

} // namespace pinned

template <std::size_t Slot>
const PinnedSlotEntries& pinnedSlotEntries() {
    // On the heap (both widths of one slot are about 80 KB), and leaked, like
    // the process-wide DispatchTable: a pinned pointer may be looked up or
    // called from another static destructor.
    static const auto* table = [] {
        auto* t = new PinnedSlotEntries{};
        pinned::Fill<Slot>::fill(*t);
        return t;
    }();
    return *table;
}

} // namespace blasius::detail

#endif // BLASIUS_MGR_LAPACKE_PINNED_SLOT_HPP
