/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file register_provider.h
 * @brief Static-link registration of a provider linked into the Consumer
 *        (ADR 0003, `docs/adr/0003-link-time-providers-register-a-symbol-table.md`).
 *
 * A provider found at run time is opened with `dlopen` and its routines found
 * with `dlsym`. A provider linked statically into the Consumer has no library
 * to open, so BLASius cannot find it by itself: the object it is linked into
 * has to hand BLASius the addresses. This header writes that code for you.
 *
 * Include it in exactly one translation unit of the object the provider is
 * linked into, after defining the provider's name, width and Symbol mangling:
 *
 * @code
 * #define BLASIUS_PROVIDER_NAME   "myblas"            // required: a provider word
 * #define BLASIUS_PROVIDER_WIDTH  BLASIUS_WIDTH_ILP64 // required: never probed
 * #define BLASIUS_PROVIDER_PREFIX my_                 // optional: tokens, empty when undefined
 * #define BLASIUS_PROVIDER_SUFFIX 64_                 // optional: tokens, empty when undefined
 * #include <blasius/register_provider.h>
 * @endcode
 *
 * How it works: it expands the routine tables (cblas_functions.inc,
 * lapacke_functions.inc, and fortran_functions.inc, whose names take an
 * underscore before the suffix: `my_dgemm_64_` above) and the thread-control and
 * init entry points into a
 * symbol table compiled against the provider's own mangled names, and a
 * constructor that hands the table to blasius_register_provider(). The
 * provider then becomes available by name; it is not made Active (ADR 0004):
 * select it with `provider = myblas` from any configuration source, or make a
 * Consumer default for it from the Consumer's own init code.
 *
 * Every entry is a weak undefined reference, so a routine the provider lacks
 * is a NULL entry, which is a Gap, never a link error. A weak reference does
 * not pull a member out of a static archive: link the provider whole-archive
 * (`$<LINK_LIBRARY:WHOLE_ARCHIVE,...>`), or every entry comes out NULL.
 *
 * - ELF: the routine entries are `weak` and `hidden`. A hidden reference
 *   binds only inside the linked object, so an entry the provider lacks stays
 *   NULL even when another library in the process exports the name (no
 *   Capture). The plain-named thread-control entries of MKL and the OpenMP
 *   runtime stay default visibility, because those come from a shared
 *   runtime the provider depends on.
 * - Mach-O: not supported yet, and refused below: Apple's linker rejects an
 *   entry the provider lacks. Only BLASius's own embedded Shipped baseline
 *   is exempt: its build writes those entries as 0.
 *
 * The translation unit must not see a CBLAS or LAPACKE header: the entries
 * are declared as `void name(void)` (only their addresses are taken).
 *
 * BLASius's prebuilt registration objects (`blasius_static_<preset>_<width>.o`,
 * CMake `BLASius::static_<preset>_<width>`) are this header compiled for each
 * preset that has a static artifact.
 */
#ifdef BLASIUS_REGISTER_PROVIDER_H
#error "blasius/register_provider.h is included twice in one translation unit"
#endif
/** @brief Include guard: a second include in one translation unit is an error. */
#define BLASIUS_REGISTER_PROVIDER_H

#if defined(__APPLE__) && !defined(BLASIUS_RP_EMBEDDED_BASELINE)
#error "BLASius does not support static registration of a provider on macOS yet: load the provider at run time instead"
#endif

#include <stddef.h>

#include "blasius_runtime.h"

#ifndef BLASIUS_PROVIDER_NAME
#error "define BLASIUS_PROVIDER_NAME (a string literal) before including blasius/register_provider.h"
#endif
#ifndef BLASIUS_PROVIDER_WIDTH
#error "define BLASIUS_PROVIDER_WIDTH (BLASIUS_WIDTH_LP64 or BLASIUS_WIDTH_ILP64) before including blasius/register_provider.h"
#endif
#ifndef BLASIUS_PROVIDER_PREFIX
/** @brief The provider's Symbol mangling prefix, as tokens; empty when the includer defines none. */
#define BLASIUS_PROVIDER_PREFIX
#endif
#ifndef BLASIUS_PROVIDER_SUFFIX
/** @brief The provider's Symbol mangling suffix, as tokens; empty when the includer defines none. */
#define BLASIUS_PROVIDER_SUFFIX
#endif

#define BLASIUS_RP_CAT3_(a, b, c) a##b##c
/**
 * @brief Paste three tokens into one identifier, after expanding them.
 * @param a The first part.
 * @param b The second part.
 * @param c The third part.
 */
#define BLASIUS_RP_CAT3(a, b, c) BLASIUS_RP_CAT3_(a, b, c)
#define BLASIUS_RP_STR_(x)       #x
/**
 * @brief Turn tokens into a string literal, after expanding them.
 * @param x The tokens.
 */
#define BLASIUS_RP_STR(x) BLASIUS_RP_STR_(x)
/**
 * @brief The provider's name for a spec routine: prefix + base + suffix.
 * @param base The spec name, e.g. `cblas_dgemm`.
 */
#define BLASIUS_RP_SYM(base) BLASIUS_RP_CAT3(BLASIUS_PROVIDER_PREFIX, base, BLASIUS_PROVIDER_SUFFIX)
/**
 * @brief The provider's name for a Fortran routine: prefix + base + `_` + suffix.
 * @param base The routine, e.g. `dgemm`.
 */
#define BLASIUS_RP_FORTRAN_SYM(base) BLASIUS_RP_SYM(base##_)

/*
 * The attributes of the weak references. Everything from here to the end of
 * the header is the expansion itself: the declarations, the table and the
 * constructor. Doxygen documents the header's interface, not its expansion.
 */
/** @cond BLASIUS_INTERNAL */
#ifdef __APPLE__
#define BLASIUS_RP_WEAK_LOCAL   __attribute__((weak_import))
#define BLASIUS_RP_WEAK_RUNTIME __attribute__((weak_import))
#elif defined(__GNUC__) || defined(__clang__)
#define BLASIUS_RP_WEAK_LOCAL   __attribute__((weak, visibility("hidden")))
#define BLASIUS_RP_WEAK_RUNTIME __attribute__((weak))
#else
#error "blasius/register_provider.h needs weak references (GCC or Clang)"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* The routines, under the provider's mangling. */
#define BL_FN(ret, name, params, args) void BLASIUS_RP_SYM(name)(void) BLASIUS_RP_WEAK_LOCAL;
#include "cblas_functions.inc"
#include "lapacke_functions.inc"
#undef BL_FN
#define BL_FORTRAN(result, name) void BLASIUS_RP_FORTRAN_SYM(name)(void) BLASIUS_RP_WEAK_LOCAL;
#include "fortran_functions.inc"
#undef BL_FORTRAN

/* Thread control and init: OpenBLAS's own under the provider's mangling (and
 * gotoblas_init also plain, which some builds leak), MKL's and the OpenMP
 * runtime's always plain. */
void BLASIUS_RP_SYM(openblas_set_num_threads)(void) BLASIUS_RP_WEAK_LOCAL;
void BLASIUS_RP_SYM(openblas_get_num_threads)(void) BLASIUS_RP_WEAK_LOCAL;
void BLASIUS_RP_SYM(openblas_get_parallel)(void) BLASIUS_RP_WEAK_LOCAL;
void BLASIUS_RP_SYM(gotoblas_init)(void) BLASIUS_RP_WEAK_LOCAL;
void gotoblas_init(void) BLASIUS_RP_WEAK_LOCAL;
void MKL_Set_Num_Threads(void) BLASIUS_RP_WEAK_RUNTIME;
void MKL_Get_Max_Threads(void) BLASIUS_RP_WEAK_RUNTIME;
void mkl_set_num_threads(void) BLASIUS_RP_WEAK_RUNTIME;
void mkl_get_max_threads(void) BLASIUS_RP_WEAK_RUNTIME;
void omp_set_num_threads(void) BLASIUS_RP_WEAK_RUNTIME;
void omp_get_max_threads(void) BLASIUS_RP_WEAK_RUNTIME;

#define BLASIUS_RP_ENTRY(sym) {BLASIUS_RP_STR(sym), &(sym)},

/* Initialised data, not code: a missing entry is a data relocation that
 * resolves to NULL, which every target can express. */
static const blasius_symbol blasius_rp_table_[] = {
#define BL_FN(ret, name, params, args) BLASIUS_RP_ENTRY(BLASIUS_RP_SYM(name))
#include "cblas_functions.inc"
#include "lapacke_functions.inc"
#undef BL_FN
#define BL_FORTRAN(result, name) BLASIUS_RP_ENTRY(BLASIUS_RP_FORTRAN_SYM(name))
#include "fortran_functions.inc"
#undef BL_FORTRAN
    BLASIUS_RP_ENTRY(BLASIUS_RP_SYM(openblas_set_num_threads)) BLASIUS_RP_ENTRY(BLASIUS_RP_SYM(openblas_get_num_threads))
        BLASIUS_RP_ENTRY(BLASIUS_RP_SYM(openblas_get_parallel)) BLASIUS_RP_ENTRY(BLASIUS_RP_SYM(gotoblas_init))
            BLASIUS_RP_ENTRY(gotoblas_init) BLASIUS_RP_ENTRY(MKL_Set_Num_Threads) BLASIUS_RP_ENTRY(MKL_Get_Max_Threads)
                BLASIUS_RP_ENTRY(mkl_set_num_threads) BLASIUS_RP_ENTRY(mkl_get_max_threads) BLASIUS_RP_ENTRY(omp_set_num_threads)
                    BLASIUS_RP_ENTRY(omp_get_max_threads)};

/* Registration makes the provider available only: no default, no Swap. It
 * works before libblasius's own initialisers have run. */
/* NOLINTNEXTLINE(modernize-redundant-void-arg): the header is C too, where () is an unspecified parameter list */
__attribute__((constructor)) static void blasius_rp_register_(void) {
    (void)blasius_register_provider(BLASIUS_PROVIDER_NAME, BLASIUS_PROVIDER_WIDTH, BLASIUS_RP_STR(BLASIUS_PROVIDER_PREFIX),
                                    BLASIUS_RP_STR(BLASIUS_PROVIDER_SUFFIX), blasius_rp_table_,
                                    sizeof(blasius_rp_table_) / sizeof(blasius_rp_table_[0]), (const void*)blasius_rp_table_);
}

#ifdef __cplusplus
} /* extern "C" */
#endif

#undef BLASIUS_RP_ENTRY
/** @endcond */
