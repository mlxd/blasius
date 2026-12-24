/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file dropin.c
 * @brief The drop-in libraries: the BLAS and LAPACK names an unmodified program looks for, each a
 *        jump to libblasius.
 *
 * ADR 0017 and 0018. Built once per library (src/compat/CMakeLists.txt says which names go where):
 *
 *   libblasius_scipy_lp64.so    scipy_cblas_dgemm    -> blasius_cblas_dgemm      (32-bit integers)
 *                               scipy_dgemm_         -> blasius_dgemm_
 *   libblasius_scipy_ilp64.so   scipy_cblas_dgemm64_ -> blasius_cblas_dgemm_64   (64-bit integers)
 *                               scipy_dgemm_64_      -> blasius_dgemm_64_
 *   libblas.so.3 and others     dgemm_               -> blasius_dgemm_
 *   libblas64.so.3 and others   dgemm_               -> blasius_dgemm_64_
 *   libblas64_.so.3 and others  dgemm_64_            -> blasius_dgemm_64_
 *
 * An export is one jump in assembler, with the caller's arguments and stack in place, so no
 * signature is needed for either kind of name. There is no table here: which provider serves a call
 * is libblasius's business alone, and one Swap moves these callers with all others.
 *
 * The names come from the same .inc tables as the stubs, so none can lack its target. Built with
 * -fno-lto: a link-time optimiser cannot see a name defined in assembler.
 */

#include <dlfcn.h>

/**
 * @brief The mark of a drop-in library.
 *
 * A file called libblas.so.3 can be one of these or a real provider, so BLASius looks for this name
 * in it and not at what the file is called (src/mgr/preload_source.cpp). Nothing calls it. A
 * function and not a variable: AddressSanitizer reports a variable that several libraries define.
 */
// NOLINTNEXTLINE(misc-use-internal-linkage): exported for dlsym to find
void blasius_dropin_library(void);
void blasius_dropin_library(void) {}

/**
 * @brief Put this library in the process's global scope, however it was loaded.
 *
 * A provider can put plain names there itself: oneMKL does at its first call. A module loaded later,
 * a Python extension for one, would bind to those and no longer follow a Swap.
 */
__attribute__((constructor)) static void join_global_scope(void) {
    Dl_info self;
    if (dladdr((const void*)&join_global_scope, &self) != 0) { (void)dlopen(self.dli_fname, RTLD_LAZY | RTLD_NOLOAD | RTLD_GLOBAL); }
}

/* Doxygen takes an asm declaration for a function. */
#ifndef BLASIUS_DOXYGEN
/* NOLINTBEGIN(portability-no-assembler): only an assembler definition can pass on arguments it does not know */

#ifdef __x86_64__
__asm__(".macro blasius_dropin symbol, target\n"
        ".globl \\symbol\n"
        ".type \\symbol, @function\n"
        ".p2align 4\n"
        "\\symbol:\n"
        ".cfi_startproc\n"
        "endbr64\n"
        "jmp *\\target@GOTPCREL(%rip)\n"
        ".cfi_endproc\n"
        ".size \\symbol, . - \\symbol\n"
        ".endm\n");
#elif defined(__aarch64__)
__asm__(".macro blasius_dropin symbol, target\n"
        ".globl \\symbol\n"
        ".type \\symbol, %function\n"
        ".p2align 4\n"
        "\\symbol:\n"
        ".cfi_startproc\n"
        "hint 34\n" /* bti c */
        "adrp x16, :got:\\target\n"
        "ldr x16, [x16, :got_lo12:\\target]\n"
        "br x16\n"
        ".cfi_endproc\n"
        ".size \\symbol, . - \\symbol\n"
        ".endm\n");
#else
#error "no drop-in library for this processor: src/compat/CMakeLists.txt should have left this file out"
#endif

#if BLASIUS_DROPIN_ILP64
#define BL_TARGET_C       "_64"
#define BL_TARGET_FORTRAN "_64_"
#else
#define BL_TARGET_C       ""
#define BL_TARGET_FORTRAN "_"
#endif
#define BL_FN(ret, name, params, args) \
    __asm__("blasius_dropin " BLASIUS_DROPIN_PREFIX #name BLASIUS_DROPIN_C_SUFFIX ", blasius_" #name BL_TARGET_C);
#define BL_FORTRAN(result, name) \
    __asm__("blasius_dropin " BLASIUS_DROPIN_PREFIX #name BLASIUS_DROPIN_FORTRAN_SUFFIX ", blasius_" #name BL_TARGET_FORTRAN);

__asm__(".pushsection .text");
/* X-macro tables: they expand the two macros above, so they stay after them. */
#include "blasius/fortran_functions.inc"
#ifndef BLASIUS_DROPIN_NO_CBLAS
#include "blasius/cblas_functions.inc"
#endif
#ifndef BLASIUS_DROPIN_NO_LAPACKE
#include "blasius/lapacke_functions.inc"
#endif
__asm__(".popsection");

/* NOLINTEND(portability-no-assembler) */
#endif /* BLASIUS_DOXYGEN */
