// SPDX-License-Identifier: Apache-2.0
/**
 * @file lapacke_pinned.hpp
 * @brief What the pool of pinned Adapter entries (lapacke_pinned.cpp) and the
 *        translation units of its slots (lapacke_pinned_slot.hpp) share
 *        (lapacke_route.hpp, ADR 0005).
 *
 * The slot table has room for kPinSlotCap slots per width. The
 * compiled-in slots, BLASIUS_ADAPTER_PIN_SLOTS of them, take slots
 * 0...K-1; runtime pin libraries and static pin
 * archives add slots after them, up to the cap.
 */
#ifndef BLASIUS_MGR_LAPACKE_PINNED_HPP
#define BLASIUS_MGR_LAPACKE_PINNED_HPP
#include <array>
#include <cstddef>

#include "provider_config.hpp"
#include "routine_index.hpp"

namespace blasius::lapacke_adapter {
class FortranTable;
} // namespace blasius::lapacke_adapter

namespace blasius::detail {

/**
 * @brief Slots per width the slot table has room for: the run-time cap, whatever the build compiles
 *        in.
 *
 * BLASIUS_ADAPTER_PIN_SLOTS is at most this.
 */
inline constexpr std::size_t kPinSlotCap = 64;

/**
 * @brief The `Slot` of the entries a runtime pin library compiles: its slot number is given when
 *        libblasius loads it (pin_library_abi.hpp), not at compile time.
 */
inline constexpr std::size_t kDynamicSlot = static_cast<std::size_t>(-1);

/**
 * @brief One slot's pinned entries: [width (slotIndex)][DenseRoutine], CBLAS and LAPACKE alike.
 */
using PinnedSlotEntries = std::array<std::array<void*, kDenseRoutineCount>, 2>;

/** @brief What a pinned entry calls, and the binding to put back after. */
struct PinnedTarget {
    void* fn;
    const void* previous; /**< a `const lapacke_adapter::FortranTable*`; opaque to a pin library */
};

/**
 * @brief The shared half of every pinned entry, out of line so that each entry stays small: binds
 *        slot `slot`'s Fortran table at width index `w` to this thread and returns the Adapter's
 *        entry for `routine`.
 *
 * In lapacke_pinned.cpp.
 */
PinnedTarget pinEnter(std::size_t w, std::size_t slot, DenseRoutine routine) noexcept;

/**
 * @brief The pinned entries of compiled-in slot `Slot`.
 *
 * Declared here and defined in lapacke_pinned_slot.hpp, which only the generated translation unit
 * of that slot includes and explicitly instantiates (src/mgr/CMakeLists.txt), so each slot compiles
 * on its own and the compiler's memory stays flat in K.
 */
template <std::size_t Slot>
const PinnedSlotEntries& pinnedSlotEntries();

} // namespace blasius::detail

#endif // BLASIUS_MGR_LAPACKE_PINNED_HPP
