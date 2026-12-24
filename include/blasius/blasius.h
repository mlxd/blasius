/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius.h
 * @brief The BLASius public C header: every dispatched CBLAS and LAPACKE
 *        routine, thread control, and the BLASius-owned API.
 *
 * Include this one header instead of a provider's cblas.h and lapacke.h. It
 * declares:
 * - all CBLAS functions (142): `cblas_*` (32-bit indices) and `cblas_*_64`
 *   (64-bit);
 * - all LAPACKE functions (2483): `LAPACKE_*` and `LAPACKE_*_64`;
 * - the unified thread-control calls, blasius_set_num_threads() and
 *   blasius_get_num_threads();
 * - configuration, statuses and provenance (blasius_config.h);
 * - introspection, lookups, coverage and eager load (blasius_runtime.h).
 *
 * The declarations are expanded from the same generated tables the dispatch
 * stubs are built from (cblas_functions.inc, lapacke_functions.inc), so the
 * header and the library cannot drift apart.
 *
 * ## What libblasius exports
 *
 * Only prefixed names: `blasius_cblas_dgemm` (LP64) and
 * `blasius_cblas_dgemm_64` (ILP64), likewise `blasius_LAPACKE_*` (ADR 0002,
 * `docs/adr/0002-prefixed-exports-with-compat-libraries.md`). Exporting the
 * standard names would let them capture, or be captured by, a provider's
 * identical names in the same process (see GLOSSARY.md, "Capture"). This
 * header lets source keep writing `cblas_dgemm` and decides which symbol the
 * object file references.
 *
 * ## Switches
 *
 * All optional, defined before the include, and independent of each other.
 *
 * Names, what the object file references for a source-level `cblas_dgemm`:
 * - (default): `blasius_cblas_dgemm`, through an asm label built from
 *   `__USER_LABEL_PREFIX__` (or, where the compiler has no asm labels, a
 *   macro, chosen by compiler detection). Nothing can capture the reference:
 *   the symbol exists only in libblasius.
 * - `BLASIUS_PREFIXED`: declares only the `blasius_*` spellings; no `cblas_*`
 *   or `LAPACKE_*` name is declared. Safe to share a translation unit with a
 *   stock cblas.h or lapacke.h.
 * - `BLASIUS_COMPAT`: references the standard unprefixed name
 *   (`cblas_dgemm`). The Consumer links libblasius_compat (or another provider
 *   of the standard names).
 *
 * Width, what the unsuffixed names take:
 * - (default): 32-bit integers (LP64).
 * - `BLASIUS_ILP64`: 64-bit integers: `cblas_dgemm` becomes
 *   `blasius_cblas_dgemm_64` (or, with `BLASIUS_COMPAT`, the unprefixed
 *   `cblas_dgemm` of libblasius_compat64, `-DMKL_ILP64` style).
 *
 * The `_64`-suffixed spellings (`cblas_dgemm_64`, `blasius_cblas_dgemm_64`)
 * always take 64-bit integers, in every mode.
 *
 * ## Types
 *
 * Integers are ::blasius_int (`int`) and ::blasius_int64 (`int64_t`); a
 * Consumer that spells its 64-bit index `long long` defines `BLASIUS_INT64`
 * first (blasius_types.h). CBLAS enums appear as plain `int` (ABI-identical):
 * pass the standard values (`CblasRowMajor` = 101, `CblasNoTrans` = 111, ...).
 * Complex values use the POD types from blasius_types.h.
 *
 * @code
 * #include <blasius/blasius.h>
 *
 * double x[] = {1, 2, 3}, y[] = {4, 5, 6};
 * double d = cblas_ddot(3, x, 1, y, 1);   // references blasius_cblas_ddot
 * blasius_set_num_threads(4);             // every Active provider, now and later
 * @endcode
 */
#ifndef BLASIUS_H
#define BLASIUS_H

#include <stddef.h>

#include "blasius_config.h"
#include "blasius_export.h"
#include "blasius_lapack_info.h"
#include "blasius_runtime.h"
#include "blasius_status.h"
#include "blasius_types.h"

#if defined(BLASIUS_PREFIXED) && defined(BLASIUS_COMPAT)
#error "BLASIUS_PREFIXED and BLASIUS_COMPAT are mutually exclusive"
#endif

/*
 * Asm labels (GCC, Clang) bind a declaration to an arbitrary symbol name.
 * Compilers without them get object-like macros instead
 * (blasius_name_macros.h). The choice is made here by compiler detection;
 * BLASIUS_FORCE_NAME_MACROS forces the macro path and exists for the header
 * tests, not for consumers.
 */
#if !defined(__GNUC__) && !defined(__clang__)
#define BLASIUS_USE_NAME_MACROS_ 1
#elif defined(BLASIUS_FORCE_NAME_MACROS)
#define BLASIUS_USE_NAME_MACROS_ 1
#endif

/* Mach-O prepends an underscore to C symbols; __USER_LABEL_PREFIX__ carries it.
 * Internal (the trailing `_`): the asm label every default declaration gets. */
#define BLASIUS_STR2_(x) #x
#define BLASIUS_STR_(x)  BLASIUS_STR2_(x)
/* NOLINTNEXTLINE(bugprone-macro-parentheses): sym is a string literal pasted onto the prefix */
#define BLASIUS_ASM_LABEL_(sym) __asm__(BLASIUS_STR_(__USER_LABEL_PREFIX__) sym)

/*
 * The must-use attribute: the one macro whose spelling differs by platform.
 * It goes on every LAPACKE routine that returns `info`, so a caller that drops
 * it gets a compiler warning (the reserved `info` band is in blasius_lapack_info.h).
 */
#if defined(__cplusplus) && (__cplusplus >= 201703L || (defined(_MSVC_LANG) && _MSVC_LANG >= 201703L))
#define BLASIUS_MUST_USE_ [[nodiscard]]
#elif !defined(__cplusplus) && defined(__STDC_VERSION__) && __STDC_VERSION__ >= 202311L
#define BLASIUS_MUST_USE_ [[nodiscard]]
#elif defined(__GNUC__) || defined(__clang__)
#define BLASIUS_MUST_USE_ __attribute__((warn_unused_result))
#else
#define BLASIUS_MUST_USE_
#endif

/*
 * Which table entries get it is decided from the entry's return type, by
 * pasting it onto BLASIUS_USE_RESULT_: only `BLASIUS_INT` (a `lapack_int`
 * return, always `info`) names the attribute. Every other return type the
 * tables hold (void, int, float, double, size_t) names an empty macro, so
 * `?lange`, `?lamch`, the `void` routines and all of CBLAS carry none. The
 * paste sees the table's spelling, `BLASIUS_INT`, before any width macro
 * rewrites it. A new return type in a table fails to compile here until it is
 * listed, so it cannot silently get the wrong answer.
 */
#define BLASIUS_USE_RESULT_BLASIUS_INT BLASIUS_MUST_USE_
#define BLASIUS_USE_RESULT_void
#define BLASIUS_USE_RESULT_int
#define BLASIUS_USE_RESULT_float
#define BLASIUS_USE_RESULT_double
#define BLASIUS_USE_RESULT_size_t

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Request a thread count: one count N for the whole process, delivered on every calling
 *        thread.
 *
 * It is an Application override of `threads`. BLASius records N, calls each Active provider's
 * process-wide setter now (OpenBLAS pthreads, MKL INTEL and GNU, AOCL), and re-applies N on every
 * thread that calls through BLASius, from that thread's next call, for the families whose setter
 * acts on the calling thread only (OpenMP-served providers, AOCL, Accelerate). It also applies at
 * every later Swap, including a swap back to a retained provider, and in a `fork()` child. One
 * count covers dense LP64, dense ILP64 and sparse.
 *
 * Until it is called (and no `threads` is configured) no setter is ever called, and each
 * provider's own default and environment variables apply.
 *
 * With an OpenMP-served provider the count is the calling thread's OpenMP count, so it also shapes
 * the Consumer's own later `#pragma omp parallel` regions on that thread, and the Consumer's own
 * `omp_set_num_threads` overrides it until the next set, Swap or `fork()` (set-and-leave).
 * Calls through a pointer from blasius_lookup() or a pinned Adapter entry skip the re-apply.
 *
 * @param num_threads The thread count; 0 or more. 0 means the physical cores in the process's CPU
 *                    affinity mask, worked out now (SMT siblings count once).
 * @retval BLASIUS_STATUS_OK          Recorded (and applied), including when no
 *                                    provider is loaded yet.
 * @retval BLASIUS_STATUS_BAD_VALUE   A negative count; nothing is recorded.
 * @retval BLASIUS_STATUS_UNSUPPORTED Providers are Active and none can be controlled
 *                                    (see blasius_slot_info); the count is still recorded.
 */
BLASIUS_API blasius_status blasius_set_num_threads(int num_threads);
/**
 * @brief The requested thread count.
 *
 * BLASius's own N, from any thread: it never asks a provider and never loads one. For a request of 0
 * it is the count that resolved to. Before the first BLASius call it reflects `BLASIUS_THREADS`, the
 * configuration file and a Consumer default.
 *
 * @return The count, or 0 when none has been requested.
 */
BLASIUS_API int blasius_get_num_threads(void);
/**
 * @brief The thread limit a tool should report: never 0.
 *
 * A read-only query for the Python threadpoolctl controller, which must hand back something it can
 * restore. It returns, in order:
 *  1. the requested count, as blasius_get_num_threads() does, when that is not 0;
 *  2. otherwise the Active provider's own count as the calling thread sees it (dense LP64, then
 *     ILP64): `openblas_get_num_threads`, `MKL_Get_Max_Threads`, `omp_get_max_threads` on the
 *     serving runtime, `bli_thread_get_num_threads`; 1 for a provider with no getter;
 *  3. otherwise (no provider is loaded) the physical cores in the process's CPU affinity mask, the
 *     count a request of 0 would resolve to.
 *
 * It records nothing, bumps no generation, never loads or Swaps a provider, and does not change what
 * blasius_get_num_threads() returns.
 *
 * @return A count of 1 or more.
 */
BLASIUS_API int blasius_get_effective_num_threads(void);

/**
 * @brief The library version, "MAJOR.MINOR.PATCH", for diagnostics only.
 * @return A static string; never NULL.
 */
BLASIUS_API const char* blasius_version(void);

/*
 * The routine declarations are X-macro expansions: cblas_functions.inc and
 * lapacke_functions.inc hold one `BL_FN(ret, name, params, args)` line per
 * routine, with index integers spelled `BLASIUS_INT`. Each block below defines
 * those two hooks, includes the tables, and #undefs them again.
 *
 * The prefixed spellings: always declared, always what libblasius exports.
 */
#define BLASIUS_INT                    blasius_int
#define BL_FN(ret, name, params, args) BLASIUS_USE_RESULT_##ret BLASIUS_API ret blasius_##name params;
#include "cblas_functions.inc"
#include "lapacke_functions.inc"
#undef BL_FN
#undef BLASIUS_INT

#define BLASIUS_INT                    blasius_int64
#define BL_FN(ret, name, params, args) BLASIUS_USE_RESULT_##ret BLASIUS_API ret blasius_##name##_64 params;
#include "cblas_functions.inc"
#include "lapacke_functions.inc"
#undef BL_FN
#undef BLASIUS_INT

/* The source-level spellings. */
#ifdef BLASIUS_PREFIXED
/* Nothing more: only blasius_* names exist. */

#elif defined(BLASIUS_COMPAT)
/* Unprefixed references, satisfied by libblasius_compat / _compat64 or
 * another provider of the standard names. No label, so no BLASIUS_API: these
 * symbols do not come from the libblasius import library. */
#ifdef BLASIUS_ILP64
#define BLASIUS_INT blasius_int64
#else
#define BLASIUS_INT blasius_int
#endif
#define BL_FN(ret, name, params, args) ret name params;
#include "cblas_functions.inc"
#include "lapacke_functions.inc"
#undef BL_FN
#undef BLASIUS_INT

#define BLASIUS_INT                    blasius_int64
#define BL_FN(ret, name, params, args) ret name##_64 params;
#include "cblas_functions.inc"
#include "lapacke_functions.inc"
#undef BL_FN
#undef BLASIUS_INT

#elif defined(BLASIUS_USE_NAME_MACROS_)
/* The prefixed declarations above are all there is; the macros rename every
 * source-level use onto them. */
#include "blasius_name_macros.h"

#else
/* Default: declare the source names with asm labels onto the prefixed symbols. */
#ifdef BLASIUS_ILP64
#define BLASIUS_INT                     blasius_int64
#define BLASIUS_UNSUFFIXED_LABEL_(name) "blasius_" #name "_64"
#else
#define BLASIUS_INT                     blasius_int
#define BLASIUS_UNSUFFIXED_LABEL_(name) "blasius_" #name
#endif
#define BL_FN(ret, name, params, args) \
    BLASIUS_USE_RESULT_##ret BLASIUS_API ret name params BLASIUS_ASM_LABEL_(BLASIUS_UNSUFFIXED_LABEL_(name));
#include "cblas_functions.inc"
#include "lapacke_functions.inc"
#undef BL_FN
#undef BLASIUS_UNSUFFIXED_LABEL_
#undef BLASIUS_INT

#define BLASIUS_INT                    blasius_int64
#define BL_FN(ret, name, params, args) BLASIUS_USE_RESULT_##ret BLASIUS_API ret name##_64 params BLASIUS_ASM_LABEL_("blasius_" #name "_64");
#include "cblas_functions.inc"
#include "lapacke_functions.inc"
#undef BL_FN
#undef BLASIUS_INT
#endif

#ifdef __cplusplus
}
#endif

#endif /* BLASIUS_H */
