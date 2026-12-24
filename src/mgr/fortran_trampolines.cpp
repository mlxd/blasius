// SPDX-License-Identifier: Apache-2.0
/**
 * @file fortran_trampolines.cpp
 * @brief The Fortran entry points: one signature-free trampoline per routine and width.
 *
 * `blasius_dgemm_` takes 32-bit integers and `blasius_dgemm_64_` 64-bit ones. A Fortran routine is
 * never described to BLASius: its table (generated/fortran_trampolines.inc) has names only. So an
 * entry point cannot be a C++ function, which would need the parameters to pass them on. It is a
 * trampoline: load the routine's code, ask fortranTarget (fortran_stubs.cpp) for the Active
 * provider's routine, and jump to it with the caller's arguments and stack as they were. The
 * provider returns straight to the caller, so a result of any type that comes back in registers
 * needs no care either.
 *
 * Only the integer argument registers are saved around the call. A FORTRAN 77 argument is an
 * address, and the hidden length of a CHARACTER argument is an integer, so no argument is ever in a
 * vector register.
 *
 * ELF and Mach-O on x86_64 and aarch64 only; src/mgr/CMakeLists.txt leaves this file out anywhere
 * else. The two object formats want the same instructions in another syntax, so the assembler macros
 * that open, close and name a function are written once for each, and the code once per processor. It
 * is built with -fno-lto, because the entry points are assembler definitions a link-time optimiser
 * cannot see.
 */

// NOLINTBEGIN(portability-no-assembler): only an assembler definition can pass on arguments it does not know
// Doxygen takes an asm declaration for a function.
#ifndef BLASIUS_DOXYGEN

// A static libblasius exports nothing, as BLASIUS_API says for the C stubs.
#ifdef BLASIUS_STATIC
asm(".set blasius_fortran_hidden, 1");
#else
asm(".set blasius_fortran_hidden, 0");
#endif

// What an object format decides, for a function whose name in C is `symbol`:
//   blasius_fortran_code             the section the code goes in, until .popsection
//   blasius_fortran_export symbol    others may call it: global, or hidden in a static libblasius
//   blasius_fortran_begin symbol     its label, and what comes before
//   blasius_fortran_end symbol       what comes after its last instruction
//   blasius_fortran_goto how, symbol a jump or a call to it
#ifdef __APPLE__
// Mach-O puts an underscore before a C name. Its linker takes each label for the start of a piece it
// may move or drop, which is right here: no function runs on into the next.
asm(R"(
    .macro blasius_fortran_code
    .pushsection __TEXT,__text,regular,pure_instructions
    .endm
    .macro blasius_fortran_export symbol
    .globl _\symbol
    .if blasius_fortran_hidden
    .private_extern _\symbol
    .endif
    .endm
    .macro blasius_fortran_begin symbol
    .p2align 4
_\symbol:
    .cfi_startproc
    .endm
    .macro blasius_fortran_end symbol
    .cfi_endproc
    .endm
    .macro blasius_fortran_goto how, symbol
    \how _\symbol
    .endm
)");
#else
asm(R"(
    .macro blasius_fortran_code
    .pushsection .text.blasius_fortran, "ax", %progbits
    .endm
    .macro blasius_fortran_export symbol
    .globl \symbol
    .if blasius_fortran_hidden
    .hidden \symbol
    .endif
    .endm
    .macro blasius_fortran_begin symbol
    .type \symbol, %function
    .p2align 4
\symbol:
    .cfi_startproc
    .endm
    .macro blasius_fortran_end symbol
    .cfi_endproc
    .size \symbol, . - \symbol
    .endm
    .macro blasius_fortran_goto how, symbol
    \how \symbol
    .endm
)");
#endif

// blasius_fortran_symbol: one entry point, which passes `number` (twice the routine's index, plus one
// for 64-bit integers) to the shared tail in a register no argument uses.
#ifdef __x86_64__
asm(R"(
    .macro blasius_fortran_symbol symbol, number
    blasius_fortran_export \symbol
    blasius_fortran_begin \symbol
    endbr64
    movl $\number, %eax
    blasius_fortran_goto jmp, blasius_fortran_tail
    blasius_fortran_end \symbol
    .endm

    blasius_fortran_code
    blasius_fortran_begin blasius_fortran_tail
    subq $56, %rsp
    .cfi_adjust_cfa_offset 56
    movq %rdi, 0(%rsp)
    movq %rsi, 8(%rsp)
    movq %rdx, 16(%rsp)
    movq %rcx, 24(%rsp)
    movq %r8, 32(%rsp)
    movq %r9, 40(%rsp)
    movl %eax, %edi
    blasius_fortran_goto call, blasius_detail_fortran_target
    movq %rax, %r11
    movq 0(%rsp), %rdi
    movq 8(%rsp), %rsi
    movq 16(%rsp), %rdx
    movq 24(%rsp), %rcx
    movq 32(%rsp), %r8
    movq 40(%rsp), %r9
    addq $56, %rsp
    .cfi_adjust_cfa_offset -56
    jmp *%r11
    blasius_fortran_end blasius_fortran_tail
    .popsection
)");
#elif defined(__aarch64__)
// hint 34 is `bti c`, spelled so that an assembler for the base architecture takes it.
asm(R"(
    .macro blasius_fortran_symbol symbol, number
    blasius_fortran_export \symbol
    blasius_fortran_begin \symbol
    hint 34
    mov w9, \number
    blasius_fortran_goto b, blasius_fortran_tail
    blasius_fortran_end \symbol
    .endm

    blasius_fortran_code
    blasius_fortran_begin blasius_fortran_tail
    stp x29, x30, [sp, -80]!
    .cfi_adjust_cfa_offset 80
    .cfi_rel_offset x29, 0
    .cfi_rel_offset x30, 8
    mov x29, sp
    stp x0, x1, [sp, 16]
    stp x2, x3, [sp, 32]
    stp x4, x5, [sp, 48]
    stp x6, x7, [sp, 64]
    mov w0, w9
    blasius_fortran_goto bl, blasius_detail_fortran_target
    mov x16, x0
    ldp x0, x1, [sp, 16]
    ldp x2, x3, [sp, 32]
    ldp x4, x5, [sp, 48]
    ldp x6, x7, [sp, 64]
    ldp x29, x30, [sp], 80
    .cfi_adjust_cfa_offset -80
    .cfi_restore x29
    .cfi_restore x30
    br x16
    blasius_fortran_end blasius_fortran_tail
    .popsection
)");
#else
#error "no Fortran trampoline for this processor: src/mgr/CMakeLists.txt should have left this file out"
#endif

// The row generated/fortran_trampolines.inc is written in: both widths of one routine.
asm(R"(
    .macro blasius_fortran_entry name, index
    blasius_fortran_symbol blasius_\name\()_, (2 * \index)
    blasius_fortran_symbol blasius_\name\()_64_, (2 * \index + 1)
    .endm

    blasius_fortran_code
)");
#include "generated/fortran_trampolines.inc"
asm(".popsection");

#endif // BLASIUS_DOXYGEN
// NOLINTEND(portability-no-assembler)
