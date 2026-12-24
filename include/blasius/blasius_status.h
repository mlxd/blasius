/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_status.h
 * @brief The status every BLASius-owned C call returns.
 *
 * BLASius has two kinds of C entry point. The dispatched CBLAS and LAPACKE
 * routines keep the returns their specs fix (`void`, a LAPACKE `info`), so a
 * Consumer can swap BLASius in for any provider without touching its calls.
 * Everything BLASius adds of its own (configuration, provider specs, Swap,
 * introspection) returns one ::blasius_status instead, so one switch handles
 * every failure (ADR 0005, `docs/adr/0005-c-only-abi-with-header-only-cpp-wrapper.md`).
 * The sparse Surface keeps its own ::blasius_sparse_status (blasius_sparse.h).
 *
 * Values may be added at any 0.N minor: compare against the names, never the
 * numbers. Valid C and C++.
 *
 * @code
 * blasius_status st = blasius_set_provider(BLASIUS_DENSE_LP64, &spec);
 * if (st != BLASIUS_STATUS_OK) {
 *     fprintf(stderr, "set_provider: %s\n", blasius_status_string(st));
 * }
 * @endcode
 */
/* Generated from abi/status.hpp by tools/gen_c_headers.py: do not edit (docs/DEVELOPMENT.md). */
#ifndef BLASIUS_STATUS_H
#define BLASIUS_STATUS_H

#include "blasius_export.h"

#ifdef __cplusplus
#include "abi/c_enumerator.hpp"
#include "abi/status.hpp"

using blasius_status = ::blasius::abi::status;
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_OK(blasius_status::ok);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_INCOMPLETE_IDENTITY(blasius_status::incomplete_identity);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_UNKNOWN_KEY(blasius_status::unknown_key);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_BAD_VALUE(blasius_status::bad_value);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_BUFFER_TOO_SMALL(blasius_status::buffer_too_small);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_SHADOWED(blasius_status::shadowed);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_ALREADY_RESOLVED(blasius_status::already_resolved);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_SWAPPED_WITH_BYPASS(blasius_status::swapped_with_bypass);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_LIBRARY_NOT_FOUND(blasius_status::library_not_found);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_SYMBOL_NOT_FOUND(blasius_status::symbol_not_found);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_NO_PROVIDER(blasius_status::no_provider);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_UNSUPPORTED(blasius_status::unsupported);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_PROVIDER_FAILURE(blasius_status::provider_failure);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_ISOLATION_FAILED(blasius_status::isolation_failed);
constexpr ::blasius::abi::c_enumerator<blasius_status>
    BLASIUS_STATUS_REFUSED_SAME_NAMES_BOTH_WIDTHS(blasius_status::refused_same_names_both_widths);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_REFUSED_OPENMP_FAMILY(blasius_status::refused_openmp_family);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_INTERNAL_ERROR(blasius_status::internal_error);
constexpr ::blasius::abi::c_enumerator<blasius_status> BLASIUS_STATUS_UNSERVED(blasius_status::unserved);
#else

/**
 * @brief What a BLASius-owned call did: success, a non-error outcome, or why
 *        it failed.
 *
 * Two values are not errors although they are not ::BLASIUS_STATUS_OK:
 * ::BLASIUS_STATUS_SHADOWED (the request was recorded but loses to an earlier
 * one) and ::BLASIUS_STATUS_SWAPPED_WITH_BYPASS (the Swap published). The C++
 * wrapper treats those two as values, not errors.
 *
 * A failed Swap, or a prepare that BLASius refuses, leaves the old provider
 * serving: the Swap prepares everything before it publishes anything (ADR 0009).
 */
typedef enum blasius_status {
    BLASIUS_STATUS_OK = 0,                  /**< The call did what it was asked. */
    BLASIUS_STATUS_INCOMPLETE_IDENTITY = 1, /**< A provider spec with neither name, path nor lib. */
    BLASIUS_STATUS_UNKNOWN_KEY = 2,         /**< A key that names no spec key or field. */
    BLASIUS_STATUS_BAD_VALUE = 3,           /**< A value, slot, field or pointer the call does not accept. */
    BLASIUS_STATUS_BUFFER_TOO_SMALL = 4,    /**< The caller's buffer is too small; `*needed` says how much. */
    BLASIUS_STATUS_SHADOWED = 5,            /**< Recorded, but an earlier Consumer default holds the field. */
    BLASIUS_STATUS_ALREADY_RESOLVED = 6,    /**< The configuration it targets has already resolved. */
    /** Not an error: the Swap published, but some Consumers Bypass BLASius. */
    BLASIUS_STATUS_SWAPPED_WITH_BYPASS = 7,
    BLASIUS_STATUS_LIBRARY_NOT_FOUND = 8,               /**< No library for the provider could be opened. */
    BLASIUS_STATUS_SYMBOL_NOT_FOUND = 9,                /**< The library opened but does not respond. */
    BLASIUS_STATUS_NO_PROVIDER = 10,                    /**< No provider is loaded for the index width. */
    BLASIUS_STATUS_UNSUPPORTED = 11,                    /**< Not supported here (e.g. a named lookup of provider = auto). */
    BLASIUS_STATUS_PROVIDER_FAILURE = 12,               /**< The provider library reported an error. */
    BLASIUS_STATUS_ISOLATION_FAILED = 13,               /**< Provider isolation (prime, rebind, init; ADR 0001) failed. */
    BLASIUS_STATUS_REFUSED_SAME_NAMES_BOTH_WIDTHS = 14, /**< The other width holds the same provider under the same names. */
    BLASIUS_STATUS_REFUSED_OPENMP_FAMILY = 15,          /**< A second LLVM-family OpenMP runtime object cannot share the process. */
    /** Anything else that went wrong inside BLASius (e.g. out of memory). The
     *  call changed nothing. */
    BLASIUS_STATUS_INTERNAL_ERROR = 16,
    /** The routine is Unserved: neither the Active provider nor the Baseline
     *  provider serves it, so there is no pointer to return and a call returns
     *  ::BLASIUS_LAPACK_INFO_UNSERVED (blasius_lapack_info.h; ADR 0008). */
    BLASIUS_STATUS_UNSERVED = 17,
} blasius_status;

/**
 * @brief A short, static, lower-case name for a status, for logs and messages.
 *
 * @param status The status to name; any value is accepted.
 * @return "ok", "already_resolved", ... for a known value, "unknown" for a
 *         value this library does not know. Never NULL; the string is static
 *         and must not be freed.
 */
BLASIUS_API const char* blasius_status_string(blasius_status status);

#endif

#endif /* BLASIUS_STATUS_H */
