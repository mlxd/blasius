/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pin_library_abi.h
 * @brief What a runtime pin library and libblasius agree on (ADR 0005).
 *
 * A pin library is a shared library that adds one slot of pinned Adapter entries to a built
 * libblasius, after its compiled-in slots. It is built from the same per-slot source as the
 * compiled-in slots (lapacke_pinned_slot.hpp), and exports one function,
 * #BLASIUS_PIN_LIBRARY_SYMBOL, that returns a ::blasius_pin_library.
 *
 * libblasius gives the library no symbol and takes none besides that one: the library calls back
 * through the ::blasius_pin_host it is handed, so the library needs no link against libblasius and
 * the C ABI stays what ADR 0005 says it is.
 *
 * This is the **exact-build** contract: libblasius accepts a library only if it reports the same full
 * BLASius version and the same hash of the generated CBLAS and LAPACKE tables its entries were
 * expanded from. Nothing here is versioned beyond that, so the layout may change at any release.
 */
#ifndef BLASIUS_MGR_PIN_LIBRARY_ABI_H
#define BLASIUS_MGR_PIN_LIBRARY_ABI_H
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The name of the one function a pin library exports. */
#define BLASIUS_PIN_LIBRARY_SYMBOL "blasius_pin_library_describe"

/** @brief What libblasius answers a pinned entry's entry hook: where to call, and the binding to restore. */
typedef struct blasius_pin_target {
    void* fn;             /**< the Adapter's entry for the routine */
    const void* previous; /**< opaque; passed back to ::blasius_pin_host::leave */
} blasius_pin_target;

/** @brief The functions libblasius lends a pin library. */
typedef struct blasius_pin_host {
    /**
     * @brief Bind the slot's Fortran table to the calling thread; return the Adapter's entry for
     *        `routine` and the binding to put back.
     */
    blasius_pin_target (*enter)(size_t width_index, size_t slot, size_t routine);
    /** @brief Put back the binding `enter` returned. */
    void (*leave)(size_t width_index, const void* previous);
} blasius_pin_host;

/** @brief What a pin library reports about itself. */
typedef struct blasius_pin_library {
    const char* version;    /**< the full BLASius version it was built from */
    const char* table_hash; /**< hash of the generated CBLAS and LAPACKE tables it was built from */
    /**
     * @brief Called once, before `entries`, with the host and the slot number libblasius assigned.
     *
     * Every entry of the library runs on that slot.
     */
    void (*attach)(const blasius_pin_host* host, size_t slot);
    /** @brief The slot's entries: a pointer to a PinnedSlotEntries (lapacke_pinned.hpp), valid for the process lifetime. */
    /* NOLINTNEXTLINE(modernize-redundant-void-arg): a C header; `(void)` is the C spelling of no parameters */
    const void* (*entries)(void);
} blasius_pin_library;

/**
 * @brief The linker section a statically linked pin archive puts its descriptor in
 *        (ADR 0003), and the C identifier the linker derives its bounds from.
 *
 * A pin object defines one pointer to its ::blasius_pin_library in this section; libblasius, linked
 * in the same program, walks the section from `__start_blasius_pins` to `__stop_blasius_pins`. No
 * constructor runs and nothing is opened. The name is a valid C identifier on purpose: GNU ld, gold
 * and lld define the two bounds for such a section name.
 *
 * ELF only for now. A Mach-O variant (a `__DATA,blasius_pins` section, and bounds through
 * `section$start$__DATA$blasius_pins`) is not written:
 * #BLASIUS_PIN_SECTION is undefined there, and a static pin archive does not compile.
 */
#ifdef __ELF__
#define BLASIUS_PIN_SECTION "blasius_pins"
#endif

/** @brief The type of the function #BLASIUS_PIN_LIBRARY_SYMBOL names. */
/* NOLINTNEXTLINE(modernize-redundant-void-arg): a C header; `(void)` is the C spelling of no parameters */
typedef const blasius_pin_library* (*blasius_pin_library_fn)(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* BLASIUS_MGR_PIN_LIBRARY_ABI_H */
