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
 * An export is one jump in assembler (dropin_names.S), with the caller's arguments and stack in
 * place, so no signature is needed for either kind of name. There is no table here: which provider
 * serves a call is libblasius's business alone, and one Swap moves these callers with all others.
 */

#include <dlfcn.h>

/**
 * @brief The mark of a drop-in library.
 *
 * A file called libblas.so.3 can be one of these or a real provider, so BLASius looks for this name
 * in it and not at what the file is called (src/mgr/preload_source.cpp). Nothing calls it. A
 * function and not a variable: AddressSanitizer reports a variable that several libraries define.
 */
extern void blasius_dropin_library(void);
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
