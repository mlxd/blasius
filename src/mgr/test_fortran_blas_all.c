/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_fortran_blas_all.c
 * @brief The rest of test_fortran_blas_provider.c's Fortran BLAS: a weak no-op for every Fortran
 *        BLAS routine the CBLAS Adapter reaches (its generated list), at both widths under the
 *        `fxf_` Fortran Symbol mangling.
 *
 * The strong definitions in test_fortran_blas_provider.c win where both exist. They are never
 * called with a contract to honour: tests call only the routines that file defines. The list,
 * test_fortran_blas_names.inc, is written at configure time from the Adapter's own
 * (src/cblas_adapter/generated/fortran_blas.hpp), so the two cannot disagree.
 */
#include "test_asm_label.h"

#define F32(name) "fxf_" #name "_"
#define F64(name) "fxf_" #name "_64_"

#define BL_FB(name)                                                              \
    __attribute__((weak)) void fxb32_##name(void) __asm__(ASM_LABEL(F32(name))); \
    __attribute__((weak)) void fxb32_##name(void) {}                             \
    __attribute__((weak)) void fxb64_##name(void) __asm__(ASM_LABEL(F64(name))); \
    __attribute__((weak)) void fxb64_##name(void) {}
#include "test_fortran_blas_names.inc"
#undef BL_FB
