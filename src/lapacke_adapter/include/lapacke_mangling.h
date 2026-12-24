/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file lapacke_mangling.h
 * @brief BLASius replacement for netlib's generated lapacke_mangling.h, picked up by the fetched
 *        lapack.h when the LAPACKE Adapter is compiled.
 *
 * It renames the whole Adapter, once per width, so that nothing in it can
 * collide with the exported LAPACKE_* stubs or be captured by a provider:
 *
 *   LAPACKE_dgesv  (any API_SUFFIX'd name)  -> blasius_lpk32_LAPACKE_dgesv
 *   dgesv_         (any LAPACK_GLOBAL name) -> blasius_lpk32_f_dgesv  (thunk)
 *   LAPACKE_get_nancheck                    -> blasius_lpk_get_nancheck
 *
 * with blasius_lpk64_ in place of blasius_lpk32_ when LAPACK_ILP64 is set.
 * Every Adapter object is compiled with hidden visibility, so none of these
 * leave libblasius either.
 */
#ifndef BLASIUS_LAPACKE_MANGLING_H
#define BLASIUS_LAPACKE_MANGLING_H

/** @brief Paste two tokens after expanding them (BLASIUS_LPK_CAT_ is the helper). */
#define BLASIUS_LPK_CAT_(a, b) a##b
#define BLASIUS_LPK_CAT(a, b)  BLASIUS_LPK_CAT_(a, b)

/**
 * @def BLASIUS_LPK_PREFIX
 * @brief Prefix of every renamed LAPACKE name at this width.
 * @def BLASIUS_LPK_FPREFIX
 * @brief Prefix of every Fortran thunk at this width.
 * @def BLASIUS_LPK_FSYM
 * @brief Fortran routine `idx` of the table bound to this thread at this width.
 * @def BLASIUS_LPK_FRETURNS
 * @brief The bound table's Fortran return convention at this width.
 */
#ifdef LAPACK_ILP64
#define BLASIUS_LPK_PREFIX    blasius_lpk64_
#define BLASIUS_LPK_FPREFIX   blasius_lpk64_f_
#define BLASIUS_LPK_FSYM(idx) blasius_lpk_fsym64(idx)
#define BLASIUS_LPK_FRETURNS  blasius_lpk_freturns64
#else
#define BLASIUS_LPK_PREFIX    blasius_lpk32_
#define BLASIUS_LPK_FPREFIX   blasius_lpk32_f_
#define BLASIUS_LPK_FSYM(idx) blasius_lpk_fsym32(idx)
#define BLASIUS_LPK_FRETURNS  blasius_lpk_freturns32
#endif

/**
 * @brief LAPACKE functions: BLASIUS_LPK_NAME(name) is @p name with this width's prefix.
 *
 * lapacke.h declares the plain names while the sources define and call API_SUFFIX(name), so
 * API_SUFFIX stays the identity (netlib only defines it when it is not already defined) and every
 * name is renamed by the generated list, which covers declarations, definitions and calls.
 */
#define BLASIUS_LPK_NAME(name) BLASIUS_LPK_CAT(BLASIUS_LPK_PREFIX, name)
#define API_SUFFIX(name)       name
#include "generated/renames.h"

/**
 * @brief Fortran routines: every lapack.h prototype is named through LAPACK_GLOBAL.
 *
 * The Adapter's thunks (fortran_thunks.c) define these names.
 */
#define LAPACK_GLOBAL(lcname, UCNAME) BLASIUS_LPK_CAT(BLASIUS_LPK_FPREFIX, lcname)

/**
 * @brief The few names netlib does not wrap in API_SUFFIX.
 *
 * The NaN-check flag is one flag for both widths (adapter_support.cpp).
 */
#define LAPACKE_get_nancheck       blasius_lpk_get_nancheck
#define LAPACKE_set_nancheck       blasius_lpk_set_nancheck
#define lapack_make_complex_float  BLASIUS_LPK_NAME(lapack_make_complex_float)
#define lapack_make_complex_double BLASIUS_LPK_NAME(lapack_make_complex_double)

/* Hooks into the C++ side of the Adapter (adapter_abi.h). */
#include "blasius_lpk_abi.h"

#endif /* BLASIUS_LAPACKE_MANGLING_H */
