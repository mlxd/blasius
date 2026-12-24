/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_lpk_abi.h
 * @brief Internal C ABI between the C half of the LAPACKE Adapter (netlib LAPACKE compiled per
 *        width, plus the generated Fortran thunks) and its C++ half (Fortran tables, logger,
 *        NaN-check flag).
 *
 * Every symbol here is hidden; none is exported from libblasius.
 */
#ifndef BLASIUS_LPK_ABI_H
#define BLASIUS_LPK_ABI_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Slot of each Fortran routine in a Fortran symbol table. */
enum blasius_lpk_fortran_routine {
#define BL_FR(name) BLF_##name,
#include "generated/fortran_routines.inc"
#undef BL_FR
    BLF_COUNT_,
};

/**
 * @brief Fortran routine `idx` of the table bound to this thread for the width.
 *
 * Never returns null: a missing table or routine is logged and aborts, since a thunk has no way to
 * report it (the Adapter-or-Gap check runs first).
 */
void* blasius_lpk_fsym32(int idx);
/** @brief As blasius_lpk_fsym32(), for the ILP64 table. */
void* blasius_lpk_fsym64(int idx);

/**
 * @brief Fortran return convention (ADR 0012): how the provider's Fortran functions return a REAL
 *        or COMPLEX result.
 *
 * Read from the table bound to this thread for the width. A thunk of such a function
 * calls the variant it names (generated fortran_thunks.inc); subroutine thunks never ask. Aborts
 * like blasius_lpk_fsym32/64 when no table is bound.
 */
typedef enum blasius_lpk_freturns {
    BLASIUS_LPK_RETURNS_GNU,   /**< REAL as float, COMPLEX in registers */
    BLASIUS_LPK_RETURNS_INTEL, /**< REAL as float, COMPLEX through a hidden first argument */
    BLASIUS_LPK_RETURNS_F2C,   /**< REAL as double, COMPLEX through a hidden first argument */
} blasius_lpk_freturns;
/** @brief The return convention of the LP64 table bound to this thread. */
blasius_lpk_freturns blasius_lpk_freturns32(void);
/** @brief The return convention of the ILP64 table bound to this thread. */
blasius_lpk_freturns blasius_lpk_freturns64(void);

/**
 * @brief LAPACKE_xerbla for both widths: reports through the BLASius logger.
 * @param[in] name The routine that found the error.
 * @param info netlib's code: minus the bad argument's position, or a memory-error code.
 */
void blasius_lpk_xerbla(const char* name, long long info);

/** @brief The Adapter's NaN-check flag (netlib semantics; one flag for both widths). */
int blasius_lpk_get_nancheck(void);
/** @brief Set the NaN-check flag: nonzero checks inputs for NaN, as LAPACKE_set_nancheck. */
void blasius_lpk_set_nancheck(int flag);

/** @brief A LAPACKE routine's entry point, type-erased: each routine has its own signature. */
/* NOLINTNEXTLINE(modernize-redundant-void-arg): the header is C, where () is an unspecified parameter list */
typedef void (*blasius_lpk_fn)(void);
/** @brief One LAPACKE routine built by the Adapter: its name, the Fortran routines it reaches, and its entry point. */
struct blasius_lpk_routine {
    const char* name;  /**< "LAPACKE_dgesv" */
    const char* deps;  /**< space-separated Fortran routines, "dgesv" */
    blasius_lpk_fn fn; /**< the renamed netlib wrapper; cast back to the routine's own type */
};
/**
 * @brief The routines the Adapter built at one width, for the C++ half's routine map.
 * @param[out] count Receives the number of entries.
 * @return A static array of @p count entries; never freed.
 */
const struct blasius_lpk_routine* blasius_lpk_routines32(size_t* count);
/** @brief As blasius_lpk_routines32(), for the ILP64 build. */
const struct blasius_lpk_routine* blasius_lpk_routines64(size_t* count);

#ifdef __cplusplus
}
#endif

#endif /* BLASIUS_LPK_ABI_H */
