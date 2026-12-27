/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_runtime.h
 * @brief BLASius at run time: introspection, lookups, coverage, Bypass
 *        detection, eager load, static-link registration and build facts.
 *
 * This is the run-time half of the BLASius-owned C ABI (ADR 0005), beside
 * the configuration half in blasius_config.h. Where configuration says what
 * BLASius should do, these calls report what it is doing and let a Consumer
 * reach past dispatch:
 *
 * | Call                          | What it answers or does                              |
 * |-------------------------------|------------------------------------------------------|
 * | blasius_get_slot_info()       | what a Slot's Active provider is, and its Swaps      |
 * | blasius_lookup()              | what dispatch would call now for a routine           |
 * | blasius_lookup_raw()          | a provider's own symbol, verbatim                    |
 * | blasius_lookup_named()        | a routine of a named provider, without publishing it |
 * | blasius_get_coverage()        | every Gap of a dense Slot, and where each goes       |
 * | blasius_get_route()           | which provider serves one routine, and how           |
 * | blasius_get_bypasses()        | which Consumers Bypass BLASius at a dense Slot       |
 * | blasius_scan_bypasses()       | which loaded modules call another BLAS, linked to    |
 * |                               | BLASius or not                                       |
 * | blasius_load_all()            | open every configured Slot's providers now           |
 * | blasius_register_provider()   | make a statically linked provider available          |
 * | blasius_get_build_info()      | what this libblasius was built with                  |
 *
 * Buffer protocol, shared with blasius_explain(): every string (and array)
 * of a result lands in the caller's `buf[0..cap)`, which must outlive the
 * result, so nothing is allocated for the caller to free. `*needed` (if
 * non-NULL) receives the bytes they take; if `cap` is too small the call
 * returns ::BLASIUS_STATUS_BUFFER_TOO_SMALL, and a retry with `*needed` bytes
 * succeeds unless the Slot changed in between (a Swap). `buf` needs no
 * particular alignment. On any result other than ::BLASIUS_STATUS_OK the
 * output struct is zeroed. Absent strings are NULL.
 *
 * Thread safety: every function here may be called from any thread with no
 * external lock, never throws and never aborts.
 *
 * Valid C and C++. The enums and structs may grow at any 0.N minor.
 *
 * @code
 * char buf[1024];
 * blasius_slot_info info;
 * if (blasius_get_slot_info(BLASIUS_DENSE_LP64, &info, buf, sizeof buf, NULL) == BLASIUS_STATUS_OK
 *     && info.active) {
 *     printf("dense LP64: %s after %llu Swaps\n", info.provider_name,
 *            (unsigned long long)info.swap_count);
 * }
 * @endcode
 */
/* Generated from abi/runtime.hpp by tools/gen_c_headers.py: do not edit (docs/DEVELOPMENT.md). */
#ifndef BLASIUS_RUNTIME_H
#define BLASIUS_RUNTIME_H

#include <stddef.h>
#include <stdint.h>

#include "blasius_config.h"
#include "blasius_export.h"
#include "blasius_provider_spec.h"
#include "blasius_status.h"
#include "blasius_width.h"

#ifdef __cplusplus
#include "abi/c_enumerator.hpp"
#include "abi/runtime.hpp"

using blasius_thread_control = ::blasius::abi::thread_control;
constexpr ::blasius::abi::c_enumerator<blasius_thread_control> BLASIUS_THREAD_CONTROL_UNKNOWN(blasius_thread_control::unknown);
constexpr ::blasius::abi::c_enumerator<blasius_thread_control> BLASIUS_THREAD_CONTROL_NONE(blasius_thread_control::none);
constexpr ::blasius::abi::c_enumerator<blasius_thread_control> BLASIUS_THREAD_CONTROL_OPENBLAS(blasius_thread_control::openblas);
constexpr ::blasius::abi::c_enumerator<blasius_thread_control> BLASIUS_THREAD_CONTROL_MKL(blasius_thread_control::mkl);
constexpr ::blasius::abi::c_enumerator<blasius_thread_control> BLASIUS_THREAD_CONTROL_OPENMP(blasius_thread_control::openmp);
constexpr ::blasius::abi::c_enumerator<blasius_thread_control> BLASIUS_THREAD_CONTROL_AOCL(blasius_thread_control::aocl);
constexpr ::blasius::abi::c_enumerator<blasius_thread_control> BLASIUS_THREAD_CONTROL_ACCELERATE(blasius_thread_control::accelerate);
using blasius_thread_control_kind = ::blasius::abi::thread_control_kind;
constexpr ::blasius::abi::c_enumerator<blasius_thread_control_kind> BLASIUS_THREAD_CONTROL_KIND_NONE(blasius_thread_control_kind::none);
constexpr ::blasius::abi::c_enumerator<blasius_thread_control_kind> BLASIUS_THREAD_CONTROL_KIND_COUNT(blasius_thread_control_kind::count);
constexpr ::blasius::abi::c_enumerator<blasius_thread_control_kind> BLASIUS_THREAD_CONTROL_KIND_ON_OFF(blasius_thread_control_kind::on_off);
using blasius_isolation_report = ::blasius::abi::isolation_report;
using blasius_slot_info = ::blasius::abi::slot_info;
using blasius_route = ::blasius::abi::route;
constexpr ::blasius::abi::c_enumerator<blasius_route> BLASIUS_ROUTE_NATIVE(blasius_route::native);
constexpr ::blasius::abi::c_enumerator<blasius_route> BLASIUS_ROUTE_ADAPTER(blasius_route::adapter);
constexpr ::blasius::abi::c_enumerator<blasius_route> BLASIUS_ROUTE_GAP_BASELINE(blasius_route::gap_baseline);
constexpr ::blasius::abi::c_enumerator<blasius_route> BLASIUS_ROUTE_UNSERVED(blasius_route::unserved);
constexpr ::blasius::abi::c_enumerator<blasius_route> BLASIUS_ROUTE_BASELINE_ADAPTER(blasius_route::baseline_adapter);
using blasius_routine_route = ::blasius::abi::routine_route;
using blasius_coverage = ::blasius::abi::coverage;
using blasius_bypass = ::blasius::abi::bypass;
using blasius_bypass_report = ::blasius::abi::bypass_report;
using blasius_slot_status = ::blasius::abi::slot_status;
using blasius_symbol = ::blasius::abi::symbol;
using blasius_build_info = ::blasius::abi::build_info;
#else

/**
 * @brief The thread-control family of a provider, found when it was first prepared: the setters
 *        BLASius calls to deliver the requested count (blasius_set_num_threads()).
 *
 * The family is the preset's `thread_control` fact. An OpenMP-built OpenBLAS is
 * ::BLASIUS_THREAD_CONTROL_OPENMP, never `_OPENBLAS`.
 */
typedef enum blasius_thread_control {
    BLASIUS_THREAD_CONTROL_UNKNOWN = 0,    /**< No Active provider, or not detected (sparse). */
    BLASIUS_THREAD_CONTROL_NONE = 1,       /**< Nothing to control: sequential, MKL TBB, the `serial` Shipped baseline. */
    BLASIUS_THREAD_CONTROL_OPENBLAS = 2,   /**< `openblas_set_num_threads` (pthreads build), under the provider's mangling. */
    BLASIUS_THREAD_CONTROL_MKL = 3,        /**< `MKL_Set_Num_Threads` (INTEL and GNU threading layers). */
    BLASIUS_THREAD_CONTROL_OPENMP = 4,     /**< `omp_set_num_threads` on the serving runtime, on each calling thread. */
    BLASIUS_THREAD_CONTROL_AOCL = 5,       /**< `bli_thread_set_num_threads` and its `_local`, and `fla_thread_set_num_threads`. */
    BLASIUS_THREAD_CONTROL_ACCELERATE = 6, /**< `BLASSetThreading`, on each calling thread (macOS). */
} blasius_thread_control;

/** @brief What a provider does with the requested count. */
typedef enum blasius_thread_control_kind {
    BLASIUS_THREAD_CONTROL_KIND_NONE = 0,  /**< Ignores it: no Active provider, or nothing to control. */
    BLASIUS_THREAD_CONTROL_KIND_COUNT = 1, /**< Honours the count N. */
    BLASIUS_THREAD_CONTROL_KIND_ON_OFF =
        2, /**< Accelerate: N == 1 is single-threaded, N > 1 is multi-threaded, whose count Accelerate chooses. */
} blasius_thread_control_kind;

/**
 * @brief What provider isolation did when the Active provider was first
 *        prepared (ADR 0001). All zero for a sparse Slot.
 *
 * Isolation keeps two providers that export the same names from capturing
 * each other's calls: a prime hook, rebinding of the provider's own
 * references (Linux ELF only), then its init hook.
 */
typedef struct blasius_isolation_report {
    int primed;          /**< Whether the prime hook ran. */
    int rebound;         /**< Whether rebinding ran (Linux ELF only). */
    int initialised;     /**< Whether the init hook ran. */
    uint64_t prepare_ns; /**< The whole first prepare, in nanoseconds. */
} blasius_isolation_report;

/**
 * @brief One Slot, as blasius_get_slot_info() reports it.
 *
 * With no Active provider (`active` 0) only `swap_count` and the last failure
 * are set. Strings are NULL when absent.
 */
typedef struct blasius_slot_info {
    int active;                /**< Whether the Slot has an Active provider. */
    const char* provider_name; /**< Dense: the library file name, or the registered name under static link; sparse: the provider word. */
    /** As configured (a path, or a name for the loader's search); under static link the
     *  registering object; NULL for a built-in provider. */
    const char* library_path;
    const char* prefix;                       /**< Symbol mangling; "" is the empty prefix. NULL for sparse. */
    const char* suffix;                       /**< Symbol mangling; "" is the empty suffix. NULL for sparse. */
    blasius_binding binding;                  /**< Binding mode; ::BLASIUS_BINDING_UNSET for sparse and with no Active provider. */
    blasius_thread_control thread_control;    /**< The thread-control family found at first prepare. */
    blasius_thread_control_kind control_kind; /**< What the provider does with the requested count; dense only. */
    /** The OpenMP runtime object that serves the provider's parallel regions (a path);
     *  NULL when it is not OpenMP-served, and for sparse. */
    const char* serving_runtime;
    blasius_backend backend; /**< ::BLASIUS_BACKEND_UNSET with no Active provider. */
    uint64_t swap_count;     /**< Publishes on this Slot so far, including the first. */
    /** The status of the most recent Swap on this Slot that failed;
     *  ::BLASIUS_STATUS_OK when none has. Dense only. */
    blasius_status last_failure_status;
    const char* last_failure;           /**< Why it failed ("step: status: detail"); NULL when none has. Dense only. */
    blasius_isolation_report isolation; /**< The Active provider's first prepare; dense only. */
} blasius_slot_info;

/**
 * @brief Report one Slot: its Active provider, Swaps and last failure.
 *
 * It reports the Slot as it is: it never resolves an empty Slot or opens a
 * provider, so it is safe to call from diagnostics at any time.
 *
 * @param slot One Slot, dense or sparse (not `_ALL`).
 * @param[out] out    The report; zeroed on any result but ::BLASIUS_STATUS_OK.
 * @param[out] buf    Storage for its strings (see the buffer protocol above).
 * @param      cap    The size of `buf` in bytes.
 * @param[out] needed If non-NULL, receives the bytes the strings need.
 * @retval BLASIUS_STATUS_OK               Written.
 * @retval BLASIUS_STATUS_BUFFER_TOO_SMALL `cap` is below `*needed`.
 * @retval BLASIUS_STATUS_BAD_VALUE        Not one Slot, or `out` is NULL.
 */
BLASIUS_API blasius_status blasius_get_slot_info(blasius_slot slot, blasius_slot_info* out, void* buf, size_t cap, size_t* needed);

/**
 * @brief Spec lookup: the entry point dispatch would call now for a dense
 *        routine.
 *
 * The three lookups hand back a function pointer so a Consumer can skip
 * dispatch overhead in a hot loop. The pointer is pinned to the provider it
 * was looked up in: it does not follow a later Swap, and it stays valid for
 * the process lifetime (providers are never unloaded). Cast it to the
 * routine's own type before calling.
 *
 * This one returns the Active provider's routine on `width`, or, for a Gap,
 * the Baseline provider's. On a Slot that has not resolved yet it runs
 * first-use resolution, as a call would. LAPACKE_set_nancheck and
 * LAPACKE_get_nancheck return BLASius's own.
 *
 * A routine served through an Adapter (LAPACKE or CBLAS) has no provider symbol to
 * return, so the lookup returns a pinned Adapter entry: one of a fixed pool of
 * slots per width (the build's `BLASIUS_ADAPTER_PIN_SLOTS`) is kept for each
 * provider looked up so, and a later lookup of that provider returns the same
 * pointer. When every slot holds another provider, or the build has none, the
 * lookup returns ::BLASIUS_STATUS_UNSUPPORTED and BLASius logs one Warning per
 * process; blasius_get_build_info() tells the two apart.
 *
 * @param[in]  routine A canonical spec name ("cblas_dgemm", "LAPACKE_dgesv")
 *                     with no width suffix.
 * @param      width   Picks the LP64 or ILP64 entry point.
 * @param[out] fn      Receives the entry point; NULL on any status but
 *                     ::BLASIUS_STATUS_OK.
 * @retval BLASIUS_STATUS_OK               Found.
 * @retval BLASIUS_STATUS_BAD_VALUE        Not a dispatched routine.
 * @retval BLASIUS_STATUS_NO_PROVIDER      Nothing could be loaded.
 * @retval BLASIUS_STATUS_UNSERVED         Neither the Active nor the Baseline provider serves the routine.
 * @retval BLASIUS_STATUS_SYMBOL_NOT_FOUND The provider lacks the routine, and `on_missing` is `abort`.
 * @retval BLASIUS_STATUS_UNSUPPORTED      An Adapter route with no pin slot left.
 *
 * @code
 * void (*fn)(void) = NULL;
 * if (blasius_lookup("cblas_ddot", BLASIUS_WIDTH_LP64, &fn) == BLASIUS_STATUS_OK) {
 *     double (*ddot)(int, const double*, int, const double*, int) =
 *         (double (*)(int, const double*, int, const double*, int))fn;
 *     double d = ddot(n, x, 1, y, 1);
 * }
 * @endcode
 */
BLASIUS_API blasius_status blasius_lookup(const char* routine, blasius_width width, void (**fn)(void));

/**
 * @brief Raw lookup: a symbol exactly as given, in the Active provider.
 *
 * For provider-native extensions (`MKL_*`, `openblas_*`, ...) that no Surface
 * covers. No Symbol mangling is applied. It resolves the Slot first, as spec
 * lookup does, and the pointer is pinned the same way.
 *
 * @param[in]  symbol The provider's own symbol name.
 * @param      width  Which dense Slot's Active provider to search.
 * @param[out] fn     Receives the symbol; NULL on any status but
 *                    ::BLASIUS_STATUS_OK.
 * @retval BLASIUS_STATUS_OK               Found.
 * @retval BLASIUS_STATUS_NO_PROVIDER      Nothing could be loaded.
 * @retval BLASIUS_STATUS_SYMBOL_NOT_FOUND The provider does not export it.
 */
BLASIUS_API blasius_status blasius_lookup_raw(const char* symbol, blasius_width width, void (**fn)(void));

/**
 * @brief Named lookup: spec lookup in a provider that need not be the Active
 *        one, without publishing it.
 *
 * The provider goes through the full Swap prepare (open, isolation, the
 * responds check, thread control, the requested thread count, prepare
 * refusals) but is not published: the Active provider, the Swap counter and
 * blasius_get_slot_info() do not move. It stays prepared, so a later Swap to
 * it is cheap.
 *
 * @param[in]  spec    The provider to look in; `provider = auto` is
 *                     ::BLASIUS_STATUS_UNSUPPORTED.
 * @param      width   Picks the LP64 or ILP64 entry point.
 * @param[in]  routine A canonical spec name, as for blasius_lookup().
 * @param[out] fn      Receives the entry point; NULL on any status but
 *                     ::BLASIUS_STATUS_OK.
 * @return ::BLASIUS_STATUS_OK, or on a prepare failure the status a Swap
 *         would return (e.g. ::BLASIUS_STATUS_LIBRARY_NOT_FOUND), with
 *         nothing kept.
 */
BLASIUS_API blasius_status blasius_lookup_named(const blasius_provider_spec* spec, blasius_width width, const char* routine,
                                                void (**fn)(void));

/** @brief How a dense routine is reached on one width (ADR 0008). */
typedef enum blasius_route {
    BLASIUS_ROUTE_NATIVE = 0,       /**< The Active provider exports it. */
    BLASIUS_ROUTE_ADAPTER = 1,      /**< The LAPACKE or CBLAS Adapter, over the Active provider's Fortran routines. */
    BLASIUS_ROUTE_GAP_BASELINE = 2, /**< A Gap, served by the Baseline provider ("gap->baseline"). */
    BLASIUS_ROUTE_UNSERVED = 3,     /**< Neither the Active nor the Baseline provider serves it. */
    /** A Gap, served by a pinned Adapter entry (LAPACKE or CBLAS) over the Baseline provider's Fortran LAPACK or BLAS ("baseline_adapter").
     */
    BLASIUS_ROUTE_BASELINE_ADAPTER = 4,
} blasius_route;

/** @brief Which provider serves one routine, and by which route. */
typedef struct blasius_routine_route {
    const char* routine;  /**< The canonical spec name. */
    blasius_route route;  /**< How it is reached. */
    const char* provider; /**< The serving provider's library path; NULL when Unserved. */
} blasius_routine_route;

/** @brief The Active provider's coverage of a dense Slot (CBLAS and LAPACKE). */
typedef struct blasius_coverage {
    const char* active_provider;   /**< The Active provider's library path. */
    const char* baseline_provider; /**< The Baseline provider's library path; NULL when no routine needed it, or none could be opened. */
    size_t routine_count;          /**< Dispatched routines (LAPACKE_set/get_nancheck are BLASius's own, not counted). */
    size_t native_count;           /**< Of those, exported by the Active provider. */
    size_t adapter_count;          /**< Of those, served through an Adapter. */
    /** Every other routine, in index order, each ::BLASIUS_ROUTE_GAP_BASELINE,
     *  ::BLASIUS_ROUTE_BASELINE_ADAPTER or ::BLASIUS_ROUTE_UNSERVED: `native_count + adapter_count + n_gaps ==
     *  routine_count`. */
    const blasius_routine_route* gaps;
    size_t n_gaps; /**< The length of `gaps`. */
} blasius_coverage;

/**
 * @brief Every Gap of a dense Slot's Active provider, and where each goes.
 *
 * On demand: it probes every routine name (a few ms), changes no dispatch
 * entry, and never runs during a Swap on that width (it waits for it). When
 * the Active provider has a Gap it opens the Baseline provider, to see
 * whether it can serve it. It does not resolve an empty Slot.
 *
 * @param slot ::BLASIUS_DENSE_LP64 or ::BLASIUS_DENSE_ILP64.
 * @param[out] out    The coverage; zeroed on any result but ::BLASIUS_STATUS_OK.
 * @param[out] buf    Storage for the gaps array and every string.
 * @param      cap    The size of `buf` in bytes.
 * @param[out] needed If non-NULL, receives the bytes needed.
 * @retval BLASIUS_STATUS_OK               Written.
 * @retval BLASIUS_STATUS_BUFFER_TOO_SMALL `cap` is below `*needed`.
 * @retval BLASIUS_STATUS_BAD_VALUE        Not a dense Slot.
 * @retval BLASIUS_STATUS_NO_PROVIDER      The Slot has not had its first use, eager load or Swap.
 */
BLASIUS_API blasius_status blasius_get_coverage(blasius_slot slot, blasius_coverage* out, void* buf, size_t cap, size_t* needed);

/**
 * @brief The route of one dispatched routine on a dense width.
 *
 * Probes and locks as blasius_get_coverage() does.
 *
 * @param[in]  routine A canonical spec name.
 * @param      width   The dense Slot's width.
 * @param[out] out     The route; zeroed on any result but ::BLASIUS_STATUS_OK.
 * @param[out] buf     Storage for its strings.
 * @param      cap     The size of `buf` in bytes.
 * @param[out] needed  If non-NULL, receives the bytes needed.
 * @retval BLASIUS_STATUS_OK               Written.
 * @retval BLASIUS_STATUS_BUFFER_TOO_SMALL `cap` is below `*needed`.
 * @retval BLASIUS_STATUS_BAD_VALUE        Not a dispatched routine (LAPACKE_set_nancheck and
 *                                         LAPACKE_get_nancheck are BLASius's own).
 * @retval BLASIUS_STATUS_NO_PROVIDER      The Slot has not resolved.
 */
BLASIUS_API blasius_status blasius_get_route(const char* routine, blasius_width width, blasius_routine_route* out, void* buf, size_t cap,
                                             size_t* needed);

/**
 * @brief One Consumer whose standard names at a Slot's width bind straight to
 *        another object: a Bypass (GLOSSARY.md).
 *
 * Those calls never reach BLASius, so Swaps, Gaps and thread control do not
 * apply to them. The cause is a provider ahead of BLASius on the Consumer's
 * link line or, for a Consumer linking the override library, a provider in
 * `LD_PRELOAD` or earlier in load order.
 */
typedef struct blasius_bypass {
    const char* consumer; /**< The Consumer's path. */
    const char* object;   /**< The path of the object those names bind to. */
    size_t routines;      /**< How many routines of this width bind there. */
} blasius_bypass;

/** @brief The Bypasses at one dense Slot. */
typedef struct blasius_bypass_report {
    const blasius_bypass* bypasses; /**< NULL when `n_bypasses` is 0. */
    size_t n_bypasses;              /**< The length of `bypasses`. */
} blasius_bypass_report;

/**
 * @brief The Bypasses found at a dense Slot's most recent publish.
 *
 * The read-only Consumer scan runs at each publish of the Slot (a Swap, or
 * its first-use resolution), never per call; a Swap that found any returned
 * ::BLASIUS_STATUS_SWAPPED_WITH_BYPASS and published anyway. This call
 * reports that scan and never scans itself, so a Consumer loaded since is
 * seen at the next Swap.
 *
 * A Consumer here is a loaded object that depends on libblasius or
 * libblasius_override. Detection is best-effort and covers dynamic Bypass
 * only: a static Bypass (a provider archive linked ahead of BLASius::compat)
 * leaves nothing to scan at run time, and only `blasius_check_names` flags
 * it, at link time.
 *
 * @param slot ::BLASIUS_DENSE_LP64 or ::BLASIUS_DENSE_ILP64.
 * @param[out] out    One entry per Consumer and object, sorted by Consumer
 *                    then object; zeroed on any result but ::BLASIUS_STATUS_OK.
 * @param[out] buf    Storage for the array and its strings.
 * @param      cap    The size of `buf` in bytes.
 * @param[out] needed If non-NULL, receives the bytes needed.
 * @retval BLASIUS_STATUS_OK               Written.
 * @retval BLASIUS_STATUS_BUFFER_TOO_SMALL `cap` is below `*needed`.
 * @retval BLASIUS_STATUS_BAD_VALUE        Not a dense Slot.
 * @retval BLASIUS_STATUS_NO_PROVIDER      The Slot has not published yet.
 */
BLASIUS_API blasius_status blasius_get_bypasses(blasius_slot slot, blasius_bypass_report* out, void* buf, size_t cap, size_t* needed);

/**
 * @brief The Bypasses among every module loaded now, whether or not it depends on BLASius: each
 *        one whose BLAS or LAPACK calls, at a dense Slot's width, go to another library.
 *
 * For a program that was not built for BLASius and is served through a drop-in library, such as
 * NumPy and SciPy after `import blasius.dropin`: its modules don't link to BLASius, so
 * blasius_get_bypasses() leaves them out. In a program that is meant to have two BLAS libraries the
 * modules of the other one are listed too.
 *
 * It scans at each call, opens no provider, and changes neither what a Swap returns nor what
 * blasius_get_bypasses() reports. It counts C and Fortran names, plain (`cblas_dgemm`, `dgemm_`)
 * and with the prefix `scipy_`; a suffix `_64` or `64_` means 64-bit integers, and a name without
 * one is taken for 32-bit ones. The calls a BLAS or LAPACK library makes itself are left out. A
 * module with a copy of BLAS inside it, and one that looks its routines up with dlsym(), can't be
 * seen.
 *
 * @param slot ::BLASIUS_DENSE_LP64 or ::BLASIUS_DENSE_ILP64.
 * @param[out] out    One entry per module and object, sorted by module then
 *                    object; zeroed on any result but ::BLASIUS_STATUS_OK.
 * @param[out] buf    Storage for the array and its strings.
 * @param      cap    The size of `buf` in bytes.
 * @param[out] needed If non-NULL, receives the bytes needed.
 * @retval BLASIUS_STATUS_OK               Written.
 * @retval BLASIUS_STATUS_BUFFER_TOO_SMALL `cap` is below `*needed`.
 * @retval BLASIUS_STATUS_BAD_VALUE        Not a dense Slot.
 * @retval BLASIUS_STATUS_UNSUPPORTED      Not available on this platform: it needs Linux.
 */
BLASIUS_API blasius_status blasius_scan_bypasses(blasius_slot slot, blasius_bypass_report* out, void* buf, size_t cap, size_t* needed);

/** @brief One Slot's outcome of blasius_load_all(). */
typedef struct blasius_slot_status {
    blasius_slot slot;     /**< The Slot. */
    blasius_status status; /**< ::BLASIUS_STATUS_OK, or why it has no Active and Baseline provider open. */
} blasius_slot_status;

/**
 * @brief Open, now, the Active and Baseline providers of every configured
 *        Slot.
 *
 * A configured Slot is one whose `provider` or `baseline` some configuration
 * source states. Nothing else is opened, never every provider on the
 * machine. A Slot that has not resolved resolves here, as at its first call;
 * a configured provider that cannot be used falls back as it would there
 * (with a Warning). Use it to pay the load cost at start-up instead of at the
 * first BLAS call.
 *
 * Each entry's status is ::BLASIUS_STATUS_OK when the Slot has an Active
 * provider and a Baseline provider open, else why not:
 * - the configured provider's failure (e.g. ::BLASIUS_STATUS_LIBRARY_NOT_FOUND)
 *   when this call resolved the Slot and that provider could not be used, so
 *   the Slot fell back;
 * - ::BLASIUS_STATUS_NO_PROVIDER when no provider could be loaded at all;
 * - ::BLASIUS_STATUS_LIBRARY_NOT_FOUND when no Baseline provider could be
 *   opened, or when this call opened it and the configured one could not be
 *   used (the Shipped baseline took over).
 *
 * A Slot resolved before this call is reported as its first use left it.
 *
 * @param[out] out    One entry per configured Slot, in the order dense LP64,
 *                    dense ILP64, sparse LP64, sparse ILP64; may be NULL when
 *                    `cap` is 0.
 * @param      cap    The number of entries `out` holds.
 * @param[out] needed If non-NULL, receives the number of configured Slots
 *                    (at most 4 today).
 * @retval BLASIUS_STATUS_OK               Every entry was written, whatever the entries say.
 * @retval BLASIUS_STATUS_BUFFER_TOO_SMALL `cap` is below `*needed`; nothing was opened.
 */
BLASIUS_API blasius_status blasius_load_all(blasius_slot_status* out, size_t cap, size_t* needed);

/**
 * @brief One entry of a registered provider's symbol table.
 *
 * Under static link there is no library to `dlsym`, so the provider's object
 * hands BLASius the (name, address) pairs runtime load would have looked up.
 */
typedef struct blasius_symbol {
    const char* name; /**< The name the provider defines, spelled as linked (its Symbol mangling applied). */
    /** @brief Its address, or NULL when the provider lacks it (a Gap). */
    void (*fn)(void);
} blasius_symbol;

/**
 * @brief Make a provider linked into the calling object (static link)
 *        available by name.
 *
 * It is never made Active and sets no Consumer default (ADR 0004):
 * `provider = <name>` from any configuration source selects it, ahead of a
 * runtime-loadable provider of the same name unless the spec says
 * `binding = runtime_load`.
 *
 * Safe to call from a constructor, before libblasius's own initialisers have
 * run. When `name` at `width` is already registered by another object, this
 * one is registered as `name@<object file name>` and an Info log names both.
 * A second registration of the same name and width from the same object
 * changes nothing.
 *
 * The prebuilt objects (`blasius_static_<preset>_<width>.o`, CMake
 * `BLASius::static_<preset>_<width>`) and register_provider.h call this; a
 * Consumer rarely calls it directly.
 *
 * @param[in] name   A provider word ("openblas", or the Consumer's own word
 *                   for a preset-less provider); a preset word brings the
 *                   preset's facts. Copied.
 * @param     width  ::BLASIUS_WIDTH_LP64 or ::BLASIUS_WIDTH_ILP64; never probed.
 * @param[in] prefix The Symbol mangling the table was compiled against; NULL
 *                   is "". Copied.
 * @param[in] suffix As `prefix`.
 * @param[in] table  `count` entries, in any order; a name listed twice keeps
 *                   its first entry. Copied.
 * @param     count  The length of `table`.
 * @param[in] object Any address inside the registering object (its
 *                   constructor, or the table). It names the object, and
 *                   the object is pinned (`RTLD_NODELETE`), so a `dlclose`
 *                   never unloads it.
 * @retval BLASIUS_STATUS_OK        Registered (or already registered from this object).
 * @retval BLASIUS_STATUS_BAD_VALUE A name that is not a word (or holds '@'), a
 *                                  width that is neither LP64 nor ILP64, a NULL
 *                                  table with a non-zero count, or an entry with
 *                                  a NULL name.
 */
BLASIUS_API blasius_status blasius_register_provider(const char* name, blasius_width width, const char* prefix, const char* suffix,
                                                     const blasius_symbol* table, size_t count, const void* object);

/**
 * @brief What this libblasius was built with, and the run-time state those
 *        build facts bound.
 *
 * Process-wide. Every field is a scalar, so no buffer is needed; fields are
 * added at the end at any 0.N minor.
 */
typedef struct blasius_build_info {
    int lapacke_adapter;   /**< Whether the LAPACKE Adapter is built in (CMake `BLASIUS_FORTRAN_ADAPTERS`). */
    int adapter_pin_slots; /**< Pinned Adapter entry slots per width compiled in (`BLASIUS_ADAPTER_PIN_SLOTS`); 0 without the Adapter. */
    int adapter_pin_slots_used[2]; /**< Slots assigned so far, per width, indexed by ::blasius_width; a run-time count. */
    int adapter_pin_cap;           /**< Slots per width at run time, at most: 64; 0 without the Adapter. */
} blasius_build_info;

/**
 * @brief Report this libblasius's build facts.
 *
 * It opens no provider and resolves no Slot, and it never waits on a lookup:
 * `adapter_pin_slots_used` is read atomically, so a concurrent lookup is
 * either counted or not.
 *
 * It explains a lookup of an Adapter-served routine that returned
 * ::BLASIUS_STATUS_UNSUPPORTED: either the pool at its width was full
 * (`adapter_pin_slots_used[width] == adapter_pin_slots`, other providers hold
 * every slot) or the build has none (`adapter_pin_slots == 0`).
 *
 * @param[out] out The build facts.
 * @retval BLASIUS_STATUS_OK        Written.
 * @retval BLASIUS_STATUS_BAD_VALUE `out` is NULL.
 */
BLASIUS_API blasius_status blasius_get_build_info(blasius_build_info* out);

#endif

#endif /* BLASIUS_RUNTIME_H */
