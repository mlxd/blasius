/* SPDX-License-Identifier: Apache-2.0 */
/*
 * dropin_names.S
 * The exported names of a drop-in library, each one jump to libblasius. dropin.c says what the
 * libraries are; src/compat/CMakeLists.txt gives the spelling:
 *
 *   BLASIUS_DROPIN_PREFIX, _C_SUFFIX, _FORTRAN_SUFFIX   what goes around a routine's name
 *   BLASIUS_DROPIN_ILP64                                whether the jumps go to the 64-bit entry points
 *
 * The names come from the same .inc tables as the stubs, so none can lack its target.
 */

#if defined(__x86_64__)
    .macro blasius_dropin symbol, target
    .globl \symbol
    .type \symbol, @function
    .p2align 4
\symbol:
    .cfi_startproc
    endbr64
    jmp *\target@GOTPCREL(%rip)
    .cfi_endproc
    .size \symbol, . - \symbol
    .endm
#elif defined(__aarch64__)
/* hint 34 is `bti c`, spelled so that an assembler for the base architecture takes it. */
    .macro blasius_dropin symbol, target
    .globl \symbol
    .type \symbol, %function
    .p2align 4
\symbol:
    .cfi_startproc
    hint 34
    adrp x16, :got:\target
    ldr x16, [x16, :got_lo12:\target]
    br x16
    .cfi_endproc
    .size \symbol, . - \symbol
    .endm
#else
#error "no drop-in library for this processor: src/compat/CMakeLists.txt should have left this file out"
#endif

#if BLASIUS_DROPIN_ILP64
#define BL_TARGET_C       _64
#define BL_TARGET_FORTRAN _64_
#else
#define BL_TARGET_C
#define BL_TARGET_FORTRAN _
#endif
/* Two steps, so that the arguments are expanded before they are joined. */
#define BL_JOIN_(prefix, name, suffix) prefix##name##suffix
#define BL_JOIN(prefix, name, suffix)  BL_JOIN_(prefix, name, suffix)

#define BL_FN(ret, name, params, args) \
    blasius_dropin BL_JOIN(BLASIUS_DROPIN_PREFIX, name, BLASIUS_DROPIN_C_SUFFIX), BL_JOIN(blasius_, name, BL_TARGET_C)
#define BL_FORTRAN(result, name) \
    blasius_dropin BL_JOIN(BLASIUS_DROPIN_PREFIX, name, BLASIUS_DROPIN_FORTRAN_SUFFIX), BL_JOIN(blasius_, name, BL_TARGET_FORTRAN)

    .text
/* X-macro tables: they expand the two macros above, so they stay after them. */
#include "blasius/fortran_functions.inc"
#ifndef BLASIUS_DROPIN_NO_CBLAS
#include "blasius/cblas_functions.inc"
#endif
#ifndef BLASIUS_DROPIN_NO_LAPACKE
#include "blasius/lapacke_functions.inc"
#endif

#include "asm_end.inc"
