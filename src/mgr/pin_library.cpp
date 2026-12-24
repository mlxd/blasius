// SPDX-License-Identifier: Apache-2.0
/**
 * @file pin_library.cpp
 * @brief A runtime pin library: one slot of pinned Adapter entries that libblasius loads after its
 *        compiled-in slots (ADR 0005).
 *
 * It is the same per-slot source as the compiled-in slots (lapacke_pinned_slot.hpp), instantiated
 * for kDynamicSlot, plus the one exported function that reports the library's exact build
 * (pin_library_abi.h): the full BLASius version, and a hash of the generated CBLAS and LAPACKE
 * tables and signatures the entries were compiled from. The build configures both into this
 * library's own pin_library_build.hpp (from pin_library_build.hpp.in):
 *
 * - `kVersion`, the project version;
 * - `kPinTableHash`, the SHA-256 of `cblas_functions.inc`, `lapacke_functions.inc` and
 *   `generated/dense_signatures.hpp` (cmake/BlasiusPinTableHash.cmake).
 *
 * libblasius accepts the library only when both equal its own.
 *
 * Two forms are built from this one file (cmake/BlasiusAddAdapterPinLibrary.cmake):
 *
 * - **Shared** (the default): a library for `adapter_pin_libs`. It exports
 *   #BLASIUS_PIN_LIBRARY_SYMBOL, which libblasius finds with `dlsym`.
 * - **Static** (`BLASIUS_PIN_STATIC`): an archive linked into the program, beside a static
 *   libblasius. It exports nothing; it puts one pointer to its description in the linker section
 *   #BLASIUS_PIN_SECTION, and libblasius walks that section (the ADR 0003 pattern), with no config,
 *   no `dlopen` and no constructor. The archive's entries share one copy of the per-slot code, so a
 *   program links at most one static pin archive.
 *
 * `BLASIUS_PIN_STATIC` stays a macro: it chooses between two namespace-scope definitions (a section
 * variable or an exported function), which `if constexpr`, a statement, cannot do.
 */
#include <cstddef>

#include "blasius/blasius_export.h"
#include "lapacke_pinned_slot.hpp"
#include "pin_library_abi.h"
#include "pin_library_build.hpp"

template const blasius::detail::PinnedSlotEntries& blasius::detail::pinnedSlotEntries<blasius::detail::kDynamicSlot>();

namespace {

/** @brief Called by libblasius once, before `entries`: keep the host and the slot. */
void attach(const blasius_pin_host* host, std::size_t slot) {
    blasius::detail::pinned::g_dynamic.slot.store(slot, std::memory_order_relaxed);
    blasius::detail::pinned::g_dynamic.host.store(host, std::memory_order_release);
}

/** @brief The slot's entries. */
const void* entries() { return &blasius::detail::pinnedSlotEntries<blasius::detail::kDynamicSlot>(); }

constexpr blasius_pin_library kLibrary{
    .version = blasius::pin_build::kVersion,
    .table_hash = blasius::pin_build::kPinTableHash,
    .attach = &attach,
    .entries = &entries,
};

} // namespace

#ifdef BLASIUS_PIN_STATIC

#ifdef BLASIUS_PIN_SECTION
namespace {

/**
 * @brief This archive's entry in the section libblasius walks.
 *
 * Not `const`: the pointer holds an address that the loader relocates, so a read-only section would
 * become a text relocation in a position-independent program. `used` and `retain` keep it through
 * the compiler's and the linker's dead-code removal, since nothing refers to it by name.
 */
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables): the linker section is the interface
#if __has_attribute(retain)
__attribute__((used, retain, section(BLASIUS_PIN_SECTION)))
#else
__attribute__((used, section(BLASIUS_PIN_SECTION)))
#endif
const blasius_pin_library* g_registration = &kLibrary;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

} // namespace
#else
#error "BLASius does not support a static pin archive on macOS yet: build the pin library shared"
#endif

#else

extern "C" {

/**
 * @brief What this library is: its exact build, and the functions libblasius loads it through.
 *
 * The one symbol libblasius looks up (BLASIUS_PIN_LIBRARY_SYMBOL).
 */
BLASIUS_API const blasius_pin_library* blasius_pin_library_describe(void) { return &kLibrary; }

} // extern "C"

#endif
