/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file asm_end.inc
 * @brief What a compiler writes at the end of every object, for the assembler sources (.S).
 *
 * Include it last. Without the ELF notes, one assembler object would give the whole library an
 * executable stack, and switch off its branch protection where the rest is built with it.
 */
#ifdef __ELF__
    .section .note.GNU-stack, "", %progbits
#if defined(__CET__)
#include <cet.h> /* the IBT and SHSTK note */
#elif defined(__ARM_FEATURE_BTI_DEFAULT)
    /* GNU_PROPERTY_AARCH64_FEATURE_1_AND: BTI. No function here signs its return address, so no PAC. */
    .section .note.gnu.property, "a", %note
    .p2align 3
    .word 4
    .word 16
    .word 5
    .asciz "GNU"
    .word 0xc0000000
    .word 4
    .word 1
    .word 0
#endif
#else
    /* Mach-O: the linker may move and drop each function on its own, as in a compiled object. */
    .subsections_via_symbols
#endif
