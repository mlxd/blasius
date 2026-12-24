/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_config.h
 * @brief Configuration from code: the two programmatic tiers, the log sink,
 *        config injection and provenance (ADR 0004, ADR 0005).
 *
 * BLASius reads its configuration from four places: the environment
 * (`BLASIUS_*`), a config file (`blasius.toml`), and two tiers set from code.
 * The two code tiers exist because two kinds of code call BLASius: the
 * application, which speaks for the whole process, and Consumer libraries,
 * which only state a preference and must not take the choice away from the
 * user (ADR 0004). So every field has one function pair:
 *
 * - `blasius_set_<field>`: an Application override. It outranks the
 *   environment and the config file. A library calls it only on its user's
 *   explicit request.
 * - `blasius_default_<field>`: a Consumer default. It is used only when the
 *   environment, the config file and any Application override say nothing
 *   about the field.
 *
 * Precedence, highest first: Application override, environment, config file
 * (`blasius.toml`, or blasius_set_config_file() / blasius_set_config_text()),
 * Consumer default, then Default search (or Best-available search with
 * `auto`). Provider identity (`provider`, `baseline`) is taken whole from the
 * highest source that states it; every other field merges on its own.
 *
 * A Slot's configuration resolves once, at its first call (or an eager load);
 * the process-wide fields resolve with the first Slot. After that:
 * - blasius_set_provider() on a resolved Slot is a Swap and returns the
 *   Swap's status. On an `_ALL` slot it is two independent Swaps, LP64 then
 *   ILP64: a failure in the second keeps what the first published.
 * - `blasius_default_<field>` returns ::BLASIUS_STATUS_ALREADY_RESOLVED, is
 *   recorded as shadowed (reason "late") and never Swaps.
 * - Any other Application override applies from then on.
 *
 * Conflicting Consumer defaults: the first writer wins; a later different one
 * returns ::BLASIUS_STATUS_SHADOWED and blasius_explain() lists it with reason
 * "conflict". Each call records the object that made it (`dladdr` on the
 * return address), which blasius_explain() reports as the caller.
 *
 * Thread safety: every function here may be called from any thread with no
 * external lock, never throws and never aborts. Invalid input returns
 * ::BLASIUS_STATUS_INCOMPLETE_IDENTITY or ::BLASIUS_STATUS_BAD_VALUE.
 *
 * Valid C and C++. The enums and structs may grow at any 0.N minor.
 *
 * @code
 * // A Consumer library states a preference; the user's environment still wins.
 * blasius_provider_spec mkl = {0};
 * mkl.name = "mkl";
 * blasius_default_provider(BLASIUS_DENSE_ALL, &mkl);
 *
 * // An application, on its user's request, picks the provider outright.
 * blasius_provider_spec openblas = {0};
 * openblas.name = "openblas";
 * blasius_set_provider(BLASIUS_DENSE_LP64, &openblas);
 * @endcode
 */
/* Generated from abi/config.hpp by tools/gen_c_headers.py: do not edit (docs/DEVELOPMENT.md). */
#ifndef BLASIUS_CONFIG_H
#define BLASIUS_CONFIG_H

#include <stddef.h>

#include "blasius_export.h"
#include "blasius_provider_spec.h"
#include "blasius_status.h"

#ifdef __cplusplus
#include "abi/c_enumerator.hpp"
#include "abi/config.hpp"

using blasius_slot = ::blasius::abi::slot;
constexpr ::blasius::abi::c_enumerator<blasius_slot> BLASIUS_SLOT_NONE(blasius_slot::slot_none);
constexpr ::blasius::abi::c_enumerator<blasius_slot> BLASIUS_DENSE_LP64(blasius_slot::dense_lp64);
constexpr ::blasius::abi::c_enumerator<blasius_slot> BLASIUS_DENSE_ILP64(blasius_slot::dense_ilp64);
constexpr ::blasius::abi::c_enumerator<blasius_slot> BLASIUS_DENSE_ALL(blasius_slot::dense_all);
constexpr ::blasius::abi::c_enumerator<blasius_slot> BLASIUS_SPARSE_LP64(blasius_slot::sparse_lp64);
constexpr ::blasius::abi::c_enumerator<blasius_slot> BLASIUS_SPARSE_ILP64(blasius_slot::sparse_ilp64);
constexpr ::blasius::abi::c_enumerator<blasius_slot> BLASIUS_SPARSE_ALL(blasius_slot::sparse_all);
using blasius_field = ::blasius::abi::field;
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_PROVIDER(blasius_field::provider);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_BASELINE(blasius_field::baseline);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_AUTO_ORDER(blasius_field::auto_order);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_THREADS(blasius_field::threads);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_ON_MISSING(blasius_field::on_missing);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_NANCHECK(blasius_field::nancheck);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_ROW_MAJOR(blasius_field::row_major);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_LOAD(blasius_field::load);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_LOG(blasius_field::log);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_PRELOAD(blasius_field::preload);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_DEFAULT_WIDTH(blasius_field::default_width);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_LOG_SINK(blasius_field::log_sink);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_ADAPTER_PIN_LIBS(blasius_field::adapter_pin_libs);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_SPARSE_ON_MISSING(blasius_field::sparse_on_missing);
constexpr ::blasius::abi::c_enumerator<blasius_field> BLASIUS_FIELD_FORTRAN_UNSERVED(blasius_field::fortran_unserved);
using blasius_on_missing = ::blasius::abi::on_missing;
constexpr ::blasius::abi::c_enumerator<blasius_on_missing> BLASIUS_ON_MISSING_BASELINE(blasius_on_missing::baseline);
constexpr ::blasius::abi::c_enumerator<blasius_on_missing> BLASIUS_ON_MISSING_ABORT(blasius_on_missing::abort);
using blasius_sparse_on_missing = ::blasius::abi::sparse_on_missing;
constexpr ::blasius::abi::c_enumerator<blasius_sparse_on_missing> BLASIUS_SPARSE_ON_MISSING_BASELINE(blasius_sparse_on_missing::baseline);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_on_missing> BLASIUS_SPARSE_ON_MISSING_ABORT(blasius_sparse_on_missing::abort);
constexpr ::blasius::abi::c_enumerator<blasius_sparse_on_missing> BLASIUS_SPARSE_ON_MISSING_STATUS(blasius_sparse_on_missing::status);
using blasius_fortran_unserved = ::blasius::abi::fortran_unserved;
constexpr ::blasius::abi::c_enumerator<blasius_fortran_unserved> BLASIUS_FORTRAN_UNSERVED_INFO(blasius_fortran_unserved::info);
constexpr ::blasius::abi::c_enumerator<blasius_fortran_unserved> BLASIUS_FORTRAN_UNSERVED_ABORT(blasius_fortran_unserved::abort);
using blasius_nancheck = ::blasius::abi::nancheck;
constexpr ::blasius::abi::c_enumerator<blasius_nancheck> BLASIUS_NANCHECK_ON(blasius_nancheck::on);
constexpr ::blasius::abi::c_enumerator<blasius_nancheck> BLASIUS_NANCHECK_OFF(blasius_nancheck::off);
using blasius_row_major = ::blasius::abi::row_major;
constexpr ::blasius::abi::c_enumerator<blasius_row_major> BLASIUS_ROW_MAJOR_EXACT(blasius_row_major::exact);
constexpr ::blasius::abi::c_enumerator<blasius_row_major> BLASIUS_ROW_MAJOR_FAST(blasius_row_major::fast);
using blasius_load = ::blasius::abi::load;
constexpr ::blasius::abi::c_enumerator<blasius_load> BLASIUS_LOAD_LAZY(blasius_load::lazy);
constexpr ::blasius::abi::c_enumerator<blasius_load> BLASIUS_LOAD_EAGER(blasius_load::eager);
using blasius_preload = ::blasius::abi::preload;
constexpr ::blasius::abi::c_enumerator<blasius_preload> BLASIUS_PRELOAD_NONE(blasius_preload::none);
constexpr ::blasius::abi::c_enumerator<blasius_preload> BLASIUS_PRELOAD_NAMED(blasius_preload::named);
constexpr ::blasius::abi::c_enumerator<blasius_preload> BLASIUS_PRELOAD_GLOBAL(blasius_preload::global);
using blasius_source = ::blasius::abi::source;
constexpr ::blasius::abi::c_enumerator<blasius_source> BLASIUS_SOURCE_APPLICATION(blasius_source::application);
constexpr ::blasius::abi::c_enumerator<blasius_source> BLASIUS_SOURCE_ENV(blasius_source::env);
constexpr ::blasius::abi::c_enumerator<blasius_source> BLASIUS_SOURCE_FILE(blasius_source::file);
constexpr ::blasius::abi::c_enumerator<blasius_source> BLASIUS_SOURCE_CONSUMER_DEFAULT(blasius_source::consumer_default);
constexpr ::blasius::abi::c_enumerator<blasius_source> BLASIUS_SOURCE_DEFAULT_SEARCH(blasius_source::default_search);
constexpr ::blasius::abi::c_enumerator<blasius_source> BLASIUS_SOURCE_AUTO(blasius_source::auto_);
using blasius_shadow_reason = ::blasius::abi::shadow_reason;
constexpr ::blasius::abi::c_enumerator<blasius_shadow_reason> BLASIUS_SHADOW_LOWER_TIER(blasius_shadow_reason::lower_tier);
constexpr ::blasius::abi::c_enumerator<blasius_shadow_reason> BLASIUS_SHADOW_CONFLICT(blasius_shadow_reason::conflict);
constexpr ::blasius::abi::c_enumerator<blasius_shadow_reason> BLASIUS_SHADOW_LATE(blasius_shadow_reason::late);
constexpr ::blasius::abi::c_enumerator<blasius_shadow_reason> BLASIUS_SHADOW_REJECTED(blasius_shadow_reason::rejected);
using blasius_caller = ::blasius::abi::caller;
using blasius_shadowed = ::blasius::abi::shadowed;
using blasius_provenance = ::blasius::abi::provenance;
using blasius_log_level = ::blasius::abi::log_level;
constexpr ::blasius::abi::c_enumerator<blasius_log_level> BLASIUS_LOG_ERROR(blasius_log_level::error);
constexpr ::blasius::abi::c_enumerator<blasius_log_level> BLASIUS_LOG_WARNING(blasius_log_level::warning);
constexpr ::blasius::abi::c_enumerator<blasius_log_level> BLASIUS_LOG_INFO(blasius_log_level::info);
constexpr ::blasius::abi::c_enumerator<blasius_log_level> BLASIUS_LOG_DEBUG(blasius_log_level::debug);
using blasius_log_event = ::blasius::abi::log_event;
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_OTHER(blasius_log_event::other);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_PROVIDER_SUBSTITUTED(blasius_log_event::provider_substituted);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_GAP_ROUTED(blasius_log_event::gap_routed);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_UNSERVED(blasius_log_event::unserved);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_CONFIG_IGNORED(blasius_log_event::config_ignored);
constexpr ::blasius::abi::c_enumerator<blasius_log_event>
    BLASIUS_LOG_EVENT_CONSUMER_DEFAULT_CONFLICT(blasius_log_event::consumer_default_conflict);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_DUPLICATE_INSTANCE(blasius_log_event::duplicate_instance);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_XERBLA(blasius_log_event::xerbla);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_CONFIG_SHADOWED(blasius_log_event::config_shadowed);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_CONFIG_DEPRECATED(blasius_log_event::config_deprecated);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_PROVIDER_OPENED(blasius_log_event::provider_opened);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE(blasius_log_event::provider_unavailable);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE(blasius_log_event::provider_incomplete);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_NO_PROVIDER(blasius_log_event::no_provider);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_SWAP(blasius_log_event::swap);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_BYPASS(blasius_log_event::bypass);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_AUTO_SEARCH(blasius_log_event::auto_search);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_THREAD_CONTROL(blasius_log_event::thread_control);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_SPARSE_DECLINED(blasius_log_event::sparse_declined);
constexpr ::blasius::abi::c_enumerator<blasius_log_event> BLASIUS_LOG_EVENT_PROVIDER_REGISTERED(blasius_log_event::provider_registered);
using blasius_log_record = ::blasius::abi::log_record;
using blasius_log_fn = ::blasius::abi::log_fn;
#else

/**
 * @brief What a request targets: one Slot (a Surface and index width), or
 *        both widths of a Surface.
 *
 * The `_ALL` values name both widths at once but are not themselves a Slot:
 * a request on one is applied to each width independently.
 */
typedef enum blasius_slot {
    BLASIUS_SLOT_NONE = -1,   /**< Only in a log record about no particular Slot; no call accepts it. */
    BLASIUS_DENSE_LP64 = 0,   /**< The dense Surface (CBLAS + LAPACKE), 32-bit indices. */
    BLASIUS_DENSE_ILP64 = 1,  /**< The dense Surface, 64-bit indices. */
    BLASIUS_DENSE_ALL = 2,    /**< Both dense Slots. */
    BLASIUS_SPARSE_LP64 = 3,  /**< The sparse Surface, 32-bit indices. */
    BLASIUS_SPARSE_ILP64 = 4, /**< The sparse Surface, 64-bit indices. */
    BLASIUS_SPARSE_ALL = 5,   /**< Both sparse Slots. */
} blasius_slot;

/**
 * @brief The configuration fields, as blasius_explain() names them.
 *
 * `PROVIDER`, `BASELINE` and `AUTO_ORDER` are per Slot; the rest are
 * process-wide.
 */
typedef enum blasius_field {
    BLASIUS_FIELD_PROVIDER = 0,           /**< The Active provider's Provider spec. */
    BLASIUS_FIELD_BASELINE = 1,           /**< The Baseline provider's Provider spec. */
    BLASIUS_FIELD_AUTO_ORDER = 2,         /**< The Best-available search order. */
    BLASIUS_FIELD_THREADS = 3,            /**< The requested thread count. */
    BLASIUS_FIELD_ON_MISSING = 4,         /**< What a call to a Gap does. */
    BLASIUS_FIELD_NANCHECK = 5,           /**< LAPACKE's NaN check. */
    BLASIUS_FIELD_ROW_MAJOR = 6,          /**< How row-major LAPACKE is served without native support. */
    BLASIUS_FIELD_LOAD = 7,               /**< Lazy or eager provider loading. */
    BLASIUS_FIELD_LOG = 8,                /**< The log level. */
    BLASIUS_FIELD_PRELOAD = 9,            /**< What the `preload` provider source means. */
    BLASIUS_FIELD_DEFAULT_WIDTH = 10,     /**< Text only (config file and environment): no setter, but reported. */
    BLASIUS_FIELD_LOG_SINK = 11,          /**< Code only (blasius_set_log_sink()); reports which tier set it. */
    BLASIUS_FIELD_ADAPTER_PIN_LIBS = 12,  /**< Runtime pin libraries that add pinned Adapter entry slots. */
    BLASIUS_FIELD_SPARSE_ON_MISSING = 13, /**< What `on_missing` says, for sparse alone; unset, sparse follows `on_missing`. */
    BLASIUS_FIELD_FORTRAN_UNSERVED = 14,  /**< Whether a Fortran LAPACK routine nothing serves reports through INFO or aborts. */
} blasius_field;

/**
 * @brief What a call to a Gap does, dense or sparse (ADR 0008).
 *
 * ::blasius_sparse_on_missing overrides it for sparse.
 */
typedef enum blasius_on_missing {
    BLASIUS_ON_MISSING_BASELINE = 0, /**< The Baseline provider serves it; the default. */
    BLASIUS_ON_MISSING_ABORT = 1,    /**< The Baseline provider is not consulted: the call logs an Error naming the routine and aborts. */
} blasius_on_missing;

/**
 * @brief What sparse does when a provider can't serve something: an operation the matrix's provider
 *        lacks, a matrix its provider declines at creation, or a named provider that can't be used.
 */
typedef enum blasius_sparse_on_missing {
    BLASIUS_SPARSE_ON_MISSING_BASELINE = 0, /**< The Baseline provider serves it, then the reference provider, which serves everything. */
    BLASIUS_SPARSE_ON_MISSING_ABORT = 1,    /**< Neither is consulted: the call logs an Error and aborts. */
    BLASIUS_SPARSE_ON_MISSING_STATUS =
        2, /**< Neither is consulted: the call returns ::BLASIUS_SPARSE_UNSUPPORTED and leaves its output untouched. */
} blasius_sparse_on_missing;

/**
 * @brief What a call to a Fortran routine does when neither the Active nor the Baseline provider has
 *        it, for a routine with an INFO argument.
 *
 * With `info`, the call reads and writes no argument but INFO: a program that ignores INFO goes on
 * with outputs that were never set. A routine without INFO logs an Error and aborts whatever this says,
 * and `on_missing=abort` aborts every such call.
 */
typedef enum blasius_fortran_unserved {
    BLASIUS_FORTRAN_UNSERVED_INFO = 0,  /**< Log an Error once, set INFO to ::BLASIUS_LAPACK_INFO_UNSERVED and return; the default. */
    BLASIUS_FORTRAN_UNSERVED_ABORT = 1, /**< Log an Error and abort. */
} blasius_fortran_unserved;

/** @brief LAPACKE's NaN check on input matrices. */
typedef enum blasius_nancheck {
    BLASIUS_NANCHECK_ON = 0,  /**< Check inputs for NaN, as reference LAPACKE does. */
    BLASIUS_NANCHECK_OFF = 1, /**< Skip the check. */
} blasius_nancheck;

/** @brief How row-major LAPACKE calls are served by a provider without them. */
typedef enum blasius_row_major {
    BLASIUS_ROW_MAJOR_EXACT = 0, /**< Transpose through a copy, exactly as reference LAPACKE does. */
    BLASIUS_ROW_MAJOR_FAST = 1,  /**< Take faster routes where the result is the same up to rounding. */
} blasius_row_major;

/** @brief When providers open: at first use, or all configured Slots at the first BLASius call. */
typedef enum blasius_load {
    BLASIUS_LOAD_LAZY = 0,  /**< Each Slot opens its providers at its own first use. */
    BLASIUS_LOAD_EAGER = 1, /**< Every configured Slot opens at the first BLASius call. */
} blasius_load;

/** @brief `preload` flags, combined with `|`. */
typedef enum blasius_preload {
    BLASIUS_PRELOAD_NONE = 0,   /**< Turns the `preload` provider source off. */
    BLASIUS_PRELOAD_NAMED = 1,  /**< The objects in `LD_PRELOAD` (`DYLD_INSERT_LIBRARIES` on macOS), in order. */
    BLASIUS_PRELOAD_GLOBAL = 2, /**< `dlsym(RTLD_DEFAULT)`, skipping BLASius's own objects. Linux only. */
} blasius_preload;

/** @brief Where a field's value came from, highest precedence first. */
typedef enum blasius_source {
    BLASIUS_SOURCE_APPLICATION = 0,      /**< An Application override (`blasius_set_*`). */
    BLASIUS_SOURCE_ENV = 1,              /**< A `BLASIUS_*` environment variable. */
    BLASIUS_SOURCE_FILE = 2,             /**< The config file, or injected config text. */
    BLASIUS_SOURCE_CONSUMER_DEFAULT = 3, /**< A Consumer default (`blasius_default_*`). */
    BLASIUS_SOURCE_DEFAULT_SEARCH = 4,   /**< Nothing stated it: the Default search. */
    BLASIUS_SOURCE_AUTO = 5,             /**< `auto_order` from the compiled-in Best-available search table. */
} blasius_source;

/** @brief Why a request did not win. */
typedef enum blasius_shadow_reason {
    BLASIUS_SHADOW_LOWER_TIER = 0, /**< Outranked by a higher source or a more specific key. */
    BLASIUS_SHADOW_CONFLICT = 1,   /**< A later Consumer default that differs from the first. */
    BLASIUS_SHADOW_LATE = 2,       /**< A Consumer default that arrived after the configuration resolved. */
    BLASIUS_SHADOW_REJECTED = 3,   /**< A bad value or unusable identity in the environment or a file; dropped. */
} blasius_shadow_reason;

/** @brief The object a programmatic request came from. */
typedef struct blasius_caller {
    const char* object; /**< The calling shared object or executable (`dladdr`), or a Python module name; NULL if unknown. */
    const char* file;   /**< The calling Python source file; NULL for C callers. */
} blasius_caller;

/** @brief A request that lost, and why. Strings are NULL when absent. */
typedef struct blasius_shadowed {
    blasius_source source;        /**< The tier the request came from. */
    const char* value;            /**< The requested value, as text. */
    blasius_caller caller;        /**< Who made it, for the programmatic tiers. */
    const char* origin;           /**< Env var name, "file:line" or "<injected>:line"; NULL for code. */
    blasius_shadow_reason reason; /**< Why it lost. */
    const char* detail;           /**< What it lost to, or why it was rejected. */
} blasius_shadowed;

/** @brief Where one field's value came from, and every request that lost. Strings are NULL when absent. */
typedef struct blasius_provenance {
    const char* value;                /**< The resolved value, as text (a Provider spec for provider and baseline). */
    blasius_source source;            /**< The tier that won. */
    blasius_caller caller;            /**< Who set it, for the programmatic tiers. */
    const char* origin;               /**< Env var name, "file:line" or "<injected>:line"; NULL for code. */
    const blasius_shadowed* shadowed; /**< `n_shadowed` requests that lost, oldest first. */
    size_t n_shadowed;                /**< The length of `shadowed`. */
} blasius_provenance;

/**
 * @brief Application override of a Slot's provider; a Swap once the Slot has
 *        resolved.
 *
 * Before the Slot's first use this is configuration. After it, the call is a
 * Swap: BLASius prepares the new provider completely (open, isolation, the
 * responds check, thread control) and only then publishes it, so calls
 * already in flight finish on the old provider and a failure leaves the old
 * one serving (ADR 0009).
 *
 * @param slot A Slot, or `_ALL` for both widths (two independent Swaps, LP64
 *             then ILP64).
 * @param[in] spec The provider to use; copied. A `path` or `lib` on an `_ALL`
 *             slot is ::BLASIUS_STATUS_BAD_VALUE: one library cannot serve
 *             both widths with one mangling.
 * @retval BLASIUS_STATUS_OK Recorded, or Swapped.
 * @retval BLASIUS_STATUS_SWAPPED_WITH_BYPASS Published, but a Consumer's
 *         standard names at that width bind straight to another object;
 *         blasius_get_bypasses() lists them.
 * @return Otherwise the Swap's failure (e.g. ::BLASIUS_STATUS_LIBRARY_NOT_FOUND),
 *         with the old provider kept.
 */
BLASIUS_API blasius_status blasius_set_provider(blasius_slot slot, const blasius_provider_spec* spec);

/**
 * @brief Consumer default for a Slot's provider; never Swaps.
 * @param slot A Slot, or `_ALL` for both widths.
 * @param[in] spec The preferred provider; copied.
 * @return ::BLASIUS_STATUS_OK, ::BLASIUS_STATUS_SHADOWED when an earlier
 *         different Consumer default holds the field, or
 *         ::BLASIUS_STATUS_ALREADY_RESOLVED after the Slot's first use.
 */
BLASIUS_API blasius_status blasius_default_provider(blasius_slot slot, const blasius_provider_spec* spec);

/**
 * @brief Application override of a Slot's Baseline provider: where Default
 *        search starts and where Gaps go (ADR 0007, ADR 0008).
 * @param slot A Slot, or `_ALL`.
 * @param[in] spec The Baseline provider; copied. `auto` is not accepted.
 * @return ::BLASIUS_STATUS_OK, or why the request was refused.
 */
BLASIUS_API blasius_status blasius_set_baseline(blasius_slot slot, const blasius_provider_spec* spec);

/**
 * @brief Consumer default for a Slot's Baseline provider.
 * @param slot A Slot, or `_ALL`.
 * @param[in] spec The Baseline provider; copied. `auto` is not accepted.
 * @return As blasius_default_provider().
 */
BLASIUS_API blasius_status blasius_default_baseline(blasius_slot slot, const blasius_provider_spec* spec);

/**
 * @brief Application override of a Slot's Best-available search order.
 * @param slot A Slot, or `_ALL`.
 * @param[in] words `n` provider words (not `auto`, no keys or paths); may be
 *            NULL when `n` is 0. Copied.
 * @param n The number of words.
 * @return ::BLASIUS_STATUS_OK, or ::BLASIUS_STATUS_BAD_VALUE for a word the
 *         order cannot hold.
 */
BLASIUS_API blasius_status blasius_set_auto_order(blasius_slot slot, const char* const* words, size_t n);

/**
 * @brief Consumer default for a Slot's Best-available search order.
 * @param slot A Slot, or `_ALL`.
 * @param[in] words `n` provider words; may be NULL when `n` is 0. Copied.
 * @param n The number of words.
 * @return As blasius_default_provider().
 */
BLASIUS_API blasius_status blasius_default_auto_order(blasius_slot slot, const char* const* words, size_t n);

/**
 * @brief Application override of the requested thread count.
 *
 * After first use this applies the count as blasius_set_num_threads() does (blasius.h).
 *
 * @param n 0 or more; 0 means the physical cores in the process's CPU affinity mask, worked out when applied.
 * @return ::BLASIUS_STATUS_OK, or ::BLASIUS_STATUS_BAD_VALUE for a negative count.
 */
BLASIUS_API blasius_status blasius_set_threads(int n);

/**
 * @brief Consumer default for the requested thread count.
 * @param n 0 or more; 0 means the physical cores in the CPU affinity mask.
 * @return As blasius_default_provider().
 */
BLASIUS_API blasius_status blasius_default_threads(int n);

/**
 * @brief Application override of what a call to a Gap does.
 * @param value The behaviour.
 * @return ::BLASIUS_STATUS_OK, or ::BLASIUS_STATUS_BAD_VALUE for an unknown value.
 */
BLASIUS_API blasius_status blasius_set_on_missing(blasius_on_missing value);

/**
 * @brief Consumer default for what a call to a Gap does.
 * @param value The behaviour.
 * @return As blasius_default_provider().
 */
BLASIUS_API blasius_status blasius_default_on_missing(blasius_on_missing value);

/**
 * @brief Application override of what sparse does when a provider can't serve something.
 *
 * It wins over `on_missing`, whichever source set that. While no source sets it, sparse follows
 * `on_missing`. Environment `BLASIUS_SPARSE_ON_MISSING`, and `sparse.on_missing` in `blasius.toml`.
 * @param value The behaviour.
 * @return ::BLASIUS_STATUS_OK, or ::BLASIUS_STATUS_BAD_VALUE for an unknown value.
 */
BLASIUS_API blasius_status blasius_set_sparse_on_missing(blasius_sparse_on_missing value);

/**
 * @brief Consumer default for what sparse does when a provider can't serve something.
 * @param value The behaviour.
 * @return As blasius_default_provider().
 */
BLASIUS_API blasius_status blasius_default_sparse_on_missing(blasius_sparse_on_missing value);

/**
 * @brief Application override of what a Fortran LAPACK routine that nothing serves does.
 *
 * Set before a routine's first call: one that has already reported through INFO goes on doing so.
 * Environment `BLASIUS_FORTRAN_UNSERVED`, and `fortran.unserved` in `blasius.toml`. Accepted on every
 * platform; it has an effect only where BLASius offers Fortran names.
 * @param value The behaviour.
 * @return ::BLASIUS_STATUS_OK, or ::BLASIUS_STATUS_BAD_VALUE for an unknown value.
 */
BLASIUS_API blasius_status blasius_set_fortran_unserved(blasius_fortran_unserved value);

/**
 * @brief Consumer default for what a Fortran LAPACK routine that nothing serves does.
 * @param value The behaviour.
 * @return As blasius_default_provider().
 */
BLASIUS_API blasius_status blasius_default_fortran_unserved(blasius_fortran_unserved value);

/**
 * @brief Application override of LAPACKE's NaN check.
 * @param value On or off.
 * @return ::BLASIUS_STATUS_OK, or ::BLASIUS_STATUS_BAD_VALUE for an unknown value.
 */
BLASIUS_API blasius_status blasius_set_nancheck(blasius_nancheck value);

/**
 * @brief Consumer default for LAPACKE's NaN check.
 * @param value On or off.
 * @return As blasius_default_provider().
 */
BLASIUS_API blasius_status blasius_default_nancheck(blasius_nancheck value);

/**
 * @brief Application override of how row-major LAPACKE is served.
 * @param value Exact or fast.
 * @return ::BLASIUS_STATUS_OK, or ::BLASIUS_STATUS_BAD_VALUE for an unknown value.
 */
BLASIUS_API blasius_status blasius_set_row_major(blasius_row_major value);

/**
 * @brief Consumer default for how row-major LAPACKE is served.
 * @param value Exact or fast.
 * @return As blasius_default_provider().
 */
BLASIUS_API blasius_status blasius_default_row_major(blasius_row_major value);

/**
 * @brief Application override of when providers open.
 * @param value Lazy or eager.
 * @return ::BLASIUS_STATUS_OK, or ::BLASIUS_STATUS_BAD_VALUE for an unknown value.
 */
BLASIUS_API blasius_status blasius_set_load(blasius_load value);

/**
 * @brief Consumer default for when providers open.
 * @param value Lazy or eager.
 * @return As blasius_default_provider().
 */
BLASIUS_API blasius_status blasius_default_load(blasius_load value);

/**
 * @brief Application override of the log level.
 * @param[in] level "error", "warning", "info" or "debug"; stored as written.
 * @return ::BLASIUS_STATUS_OK, or ::BLASIUS_STATUS_BAD_VALUE for NULL.
 */
BLASIUS_API blasius_status blasius_set_log(const char* level);

/**
 * @brief Consumer default for the log level.
 * @param[in] level "error", "warning", "info" or "debug"; stored as written.
 * @return As blasius_default_provider().
 */
BLASIUS_API blasius_status blasius_default_log(const char* level);

/**
 * @brief Application override of the runtime pin libraries: shared libraries that add pinned Adapter
 *        entry slots to this build, after its compiled-in ones (ADR 0005).
 *
 * A library is opened when a lookup first needs a slot past the ones available, never eagerly. It must
 * be built from this exact BLASius (same version, same generated tables); otherwise it is skipped with
 * one Warning. The field adds to the compiled-in slots and never removes them, and the run-time cap of
 * 64 slots per width counts both. A static libblasius ignores it, with one Warning. Environment
 * `BLASIUS_ADAPTER_PIN_LIBS` and `blasius.toml` `adapter_pin_libs` set it as a comma-separated list.
 * @param[in] paths `n` library paths (no commas), in the order they take slots; may be NULL when `n` is 0,
 *            which clears the field at this tier. Copied.
 * @param n The number of paths.
 * @return ::BLASIUS_STATUS_OK, or ::BLASIUS_STATUS_BAD_VALUE for a NULL, empty or comma-holding path.
 */
BLASIUS_API blasius_status blasius_set_adapter_pin_libs(const char* const* paths, size_t n);

/**
 * @brief Consumer default for the runtime pin libraries.
 * @param[in] paths `n` library paths; may be NULL when `n` is 0. Copied.
 * @param n The number of paths.
 * @return As blasius_default_provider().
 */
BLASIUS_API blasius_status blasius_default_adapter_pin_libs(const char* const* paths, size_t n);

/**
 * @brief Application override of what the `preload` provider source means.
 *
 * It matters only when a Slot's `provider` selects that source (the word
 * `preload`, or `binding=preload`); on its own it changes nothing. A source
 * this build did not compile in (`BLASIUS_PRELOAD_SOURCES`) is recorded,
 * Warned about and not used.
 *
 * @param flags ::BLASIUS_PRELOAD_NONE, or ::BLASIUS_PRELOAD_NAMED and/or
 *              ::BLASIUS_PRELOAD_GLOBAL; `named` when no source sets it.
 * @return ::BLASIUS_STATUS_OK, or ::BLASIUS_STATUS_BAD_VALUE for an unknown flag.
 */
BLASIUS_API blasius_status blasius_set_preload(unsigned flags);

/**
 * @brief Consumer default for what the `preload` provider source means.
 * @param flags As blasius_set_preload().
 * @return As blasius_default_provider().
 */
BLASIUS_API blasius_status blasius_default_preload(unsigned flags);

/**
 * @brief The level of a log record.
 *
 * The `log` field gates records before any sink sees them: a record reaches
 * the sink only when its level is at or below the configured one ("warning"
 * by default).
 */
typedef enum blasius_log_level {
    BLASIUS_LOG_ERROR = 1,   /**< Something failed. */
    BLASIUS_LOG_WARNING = 2, /**< Something was not as configured, but BLASius carried on. */
    BLASIUS_LOG_INFO = 3,    /**< A notable step: a provider opened, a Swap published. */
    BLASIUS_LOG_DEBUG = 4,   /**< Detail for diagnosing BLASius itself. */
} blasius_log_level;

/**
 * @brief What a log record is about.
 *
 * Members may be added at any 0.N minor; a sink treats a value it does not
 * know as ::BLASIUS_LOG_EVENT_OTHER.
 */
typedef enum blasius_log_event {
    BLASIUS_LOG_EVENT_OTHER = 0,                /**< Anything not listed below. */
    BLASIUS_LOG_EVENT_PROVIDER_SUBSTITUTED = 1, /**< A named provider could not be used; the Default search serves the Slot. */
    BLASIUS_LOG_EVENT_GAP_ROUTED = 2, /**< The Baseline provider serves a routine, or a sparse operation, that a provider lacks. */
    BLASIUS_LOG_EVENT_UNSERVED = 3, /**< A routine neither provider can serve, or a Gap that `on_missing` or `sparse.on_missing` refused. */
    BLASIUS_LOG_EVENT_CONFIG_IGNORED = 4,            /**< A config entry, variable or request that was not applied. */
    BLASIUS_LOG_EVENT_CONSUMER_DEFAULT_CONFLICT = 5, /**< Two Consumer defaults differ; the first is kept. */
    BLASIUS_LOG_EVENT_DUPLICATE_INSTANCE = 6,        /**< libblasius is loaded twice in the process. */
    BLASIUS_LOG_EVENT_XERBLA = 7,                    /**< An argument or memory error: LAPACKE_xerbla, or the CBLAS Adapter. */
    BLASIUS_LOG_EVENT_CONFIG_SHADOWED = 8,           /**< A configuration request outranked by another source. */
    BLASIUS_LOG_EVENT_CONFIG_DEPRECATED = 9,         /**< A deprecated environment variable. */
    BLASIUS_LOG_EVENT_PROVIDER_OPENED = 10,          /**< A provider (or Baseline provider) opened and was prepared. */
    BLASIUS_LOG_EVENT_PROVIDER_UNAVAILABLE = 11,     /**< A provider could not be opened, or does not respond. */
    BLASIUS_LOG_EVENT_PROVIDER_INCOMPLETE = 12,      /**< A provider opened but lacks part of a Surface or a symbol. */
    BLASIUS_LOG_EVENT_NO_PROVIDER =
        13, /**< No provider serves an index width: none could, or `on_missing` or `sparse.on_missing` refused a fallback. */
    BLASIUS_LOG_EVENT_SWAP = 14,                /**< A Swap prepared, published or failed. */
    BLASIUS_LOG_EVENT_BYPASS = 15,              /**< A Consumer's standard names bind past BLASius. */
    BLASIUS_LOG_EVENT_AUTO_SEARCH = 16,         /**< A step of the Best-available search (`auto`). */
    BLASIUS_LOG_EVENT_THREAD_CONTROL = 17,      /**< Thread-control detection, or a thread count that could not apply. */
    BLASIUS_LOG_EVENT_SPARSE_DECLINED = 18,     /**< A sparse provider declined a matrix. */
    BLASIUS_LOG_EVENT_PROVIDER_REGISTERED = 19, /**< A statically linked provider registered itself. */
} blasius_log_event;

/**
 * @brief One log record, as a sink receives it.
 *
 * Every pointer is valid only for the duration of the sink call; copy what
 * you keep. The fields may change at any 0.N minor.
 */
typedef struct blasius_log_record {
    blasius_log_level level; /**< How severe. */
    blasius_log_event event; /**< What it is about. */
    blasius_slot slot;       /**< The Slot it concerns, or ::BLASIUS_SLOT_NONE. */
    const char* routine;     /**< E.g. "dgetrf", or NULL. */
    const char* provider;    /**< The provider it concerns (spec text or library path), or NULL. */
    const char* baseline;    /**< The Baseline provider involved, or NULL. */
    const char* message;     /**< The human text, without the "blasius[level]: " prefix stderr adds. */
} blasius_log_record;

/**
 * @brief A log sink: called once per record that passes the `log` level.
 *
 * Its first argument is the `user` pointer given with the sink; its second
 * is the record, valid only during the call. (A function-pointer type
 * carries no parameter names into the generated C header.)
 */
typedef void (*blasius_log_fn)(void*, const blasius_log_record*);

/**
 * @brief Application override of where log records go.
 *
 * The Application override wins over the Consumer default; with neither set,
 * records print to stderr as "blasius[level]: message".
 *
 * Live: a set takes effect for the next record, also after the configuration
 * resolved (never ::BLASIUS_STATUS_ALREADY_RESOLVED). A concurrent record sees
 * the old or the new (fn, user) pair, never a mix, and once the call returns
 * no record reaches the sink it replaced. The exception is a sink replaced
 * from inside a sink call: that call cannot wait, so records already being
 * delivered on other threads may still reach the old sink.
 *
 * The contract a sink keeps:
 * - it may be called from any thread, and concurrently;
 * - BLASius holds none of its locks while it runs, so it may call
 *   blasius_explain(), the introspection calls, or take a language's global
 *   lock;
 * - it must not throw or longjmp. A C++ exception escaping it is caught and
 *   dropped.
 *
 * Code only: `log_sink` in blasius.toml and `BLASIUS_LOG_SINK` are reserved
 * and ignored with a Warning.
 *
 * @param fn   The sink; NULL clears this tier.
 * @param user Passed to every `fn` call; ignored when `fn` is NULL.
 * @return ::BLASIUS_STATUS_OK.
 *
 * @code
 * static void to_my_log(void* user, const blasius_log_record* rec) {
 *     my_log_write((my_log*)user, rec->level, rec->message);
 * }
 * blasius_set_log_sink(to_my_log, &app_log);
 * @endcode
 */
BLASIUS_API blasius_status blasius_set_log_sink(blasius_log_fn fn, void* user);

/**
 * @brief Consumer default for where log records go.
 * @param fn   The sink; NULL clears this tier.
 * @param user Passed to every `fn` call; ignored when `fn` is NULL.
 * @return ::BLASIUS_STATUS_OK.
 */
BLASIUS_API blasius_status blasius_default_log_sink(blasius_log_fn fn, void* user);

/**
 * @brief Use this config file in place of discovery.
 *
 * Discovery is `BLASIUS_CONFIG`, then the build's own file: `<libdir>/../etc/blasius/blasius.toml`,
 * or the one in the directory BLASius was configured with (`-DBLASIUS_CONFIG_DIR`).
 * The injected file keeps the config file's rank: the environment and
 * Application overrides still beat it.
 *
 * @param[in] path The file to read; copied.
 * @return ::BLASIUS_STATUS_OK, or ::BLASIUS_STATUS_ALREADY_RESOLVED after
 *         first use (the first BLASius call, eager load or blasius_explain()).
 */
BLASIUS_API blasius_status blasius_set_config_file(const char* path);

/**
 * @brief Use this config text in place of discovery, with the config file's rank.
 * @param[in] text TOML text, as a config file would hold; copied.
 * @return As blasius_set_config_file().
 */
BLASIUS_API blasius_status blasius_set_config_text(const char* text);

/**
 * @brief Where a field gets its value, and every request that lost to it.
 *
 * Like any first BLASius call, a first blasius_explain() reads the
 * environment and the config file; it resolves nothing.
 *
 * Buffer protocol (shared with blasius_runtime.h): every string and the
 * shadowed array land in `buf`, so the call allocates nothing the caller must
 * free. Call once to learn the size, or pass a generous buffer and retry on
 * ::BLASIUS_STATUS_BUFFER_TOO_SMALL with `*needed` bytes; the retry succeeds
 * unless the configuration changed in between.
 *
 * @param field The field to explain.
 * @param slot  One Slot (not `_ALL`) for a per-Slot field; ignored for a
 *              process-wide one.
 * @param[out] out    The provenance; zeroed on any result but ::BLASIUS_STATUS_OK.
 * @param[out] buf    Storage for every string and array of `*out`; must
 *                    outlive it. Needs no particular alignment.
 * @param      cap    The size of `buf` in bytes.
 * @param[out] needed If non-NULL, receives the bytes `*out` needs.
 * @retval BLASIUS_STATUS_OK               Written.
 * @retval BLASIUS_STATUS_BUFFER_TOO_SMALL `cap` is below `*needed`.
 * @retval BLASIUS_STATUS_BAD_VALUE        An unknown field, or a slot the field does not take.
 *
 * @code
 * char buf[4096];
 * blasius_provenance p;
 * if (blasius_explain(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_LP64, &p, buf,
 *                     sizeof buf, NULL) == BLASIUS_STATUS_OK) {
 *     printf("provider = %s (%zu requests lost)\n", p.value, p.n_shadowed);
 * }
 * @endcode
 */
BLASIUS_API blasius_status blasius_explain(blasius_field field, blasius_slot slot, blasius_provenance* out, void* buf, size_t cap,
                                           size_t* needed);

#endif

#endif /* BLASIUS_CONFIG_H */
