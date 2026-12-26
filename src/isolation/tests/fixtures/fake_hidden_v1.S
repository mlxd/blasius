/* SPDX-License-Identifier: Apache-2.0 */
/*
 * fake_hidden_v1.S
 * int fake_hidden_v1(void) { return 1; }, exported only as fake_hidden@VER_1: .symver, and the
 * definition it has to stand beside. fake_versioned.c is the rest of the library.
 */
    .text
    .globl fake_hidden_v1
    .type fake_hidden_v1, %function
fake_hidden_v1:
    .cfi_startproc
#if defined(__x86_64__)
    movl $1, %eax
#elif defined(__aarch64__)
    mov w0, 1
#else
#error "provider isolation is for x86_64 and aarch64"
#endif
    ret
    .cfi_endproc
    .size fake_hidden_v1, . - fake_hidden_v1
    .symver fake_hidden_v1, fake_hidden@VER_1

#include "../../../utils/asm_end.inc"
