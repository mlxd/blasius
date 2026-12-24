/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_fortran_provider_all.c
 * @brief The rest of test_fortran_provider.c's Fortran LAPACK: a weak no-op for every Fortran
 *        routine the LAPACKE Adapter reaches (its generated list), at both widths and under the
 *        same FX_MANGLING.
 *
 * The strong definitions in test_fortran_provider.c win where both exist. They
 * are never called with a contract to honour: tests call only the routines that
 * file defines.
 */
#include "test_asm_label.h"

#if FX_MANGLING == 2
#define F32(name) #name "$NEWLAPACK"
#define F64(name) #name "$NEWLAPACK$ILP64"
#else
#define F32(name) "fxf_" #name "_"
#define F64(name) "fxf_" #name "_64_"
#endif

#define BL_FR(name)                                                              \
    __attribute__((weak)) void fxw32_##name(void) __asm__(ASM_LABEL(F32(name))); \
    __attribute__((weak)) void fxw32_##name(void) {}                             \
    __attribute__((weak)) void fxw64_##name(void) __asm__(ASM_LABEL(F64(name))); \
    __attribute__((weak)) void fxw64_##name(void) {}
#include "generated/fortran_routines.inc"
#undef BL_FR
