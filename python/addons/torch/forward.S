/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The exports of libblasius_torch.so: dgemm_ jumps to blasius_dgemm_, and so on.
 *
 * Assembler, because a jump leaves the caller's arguments and stack in place, so no signature is
 * needed. The same as src/compat/dropin.c, for fewer names.
 */
.macro forward symbol
.globl \symbol
.type \symbol, @function
.p2align 4
\symbol:
.cfi_startproc
endbr64
jmp *blasius_\symbol@GOTPCREL(%rip)
.cfi_endproc
.size \symbol, . - \symbol
.endm

.text
#include "names.inc"

/* BLASius knows its own drop-in libraries by this name and never takes one as a provider. */
.globl blasius_dropin_library
.type blasius_dropin_library, @function
blasius_dropin_library:
endbr64
ret
.size blasius_dropin_library, . - blasius_dropin_library

.section .note.GNU-stack, "", @progbits
