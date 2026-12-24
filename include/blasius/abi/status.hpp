/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file abi/status.hpp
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
#ifndef BLASIUS_ABI_STATUS_HPP
#define BLASIUS_ABI_STATUS_HPP

// NOLINTBEGIN(performance-enum-size): a C API enum is int-sized, as its C enum is

#include "../blasius_export.h"

// NOLINTNEXTLINE(modernize-concat-nested-namespaces): C++11, the floor for C++ readers of the C headers
namespace blasius {
namespace abi {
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
enum class status : int {
    ok = 0, /**< The call did what it was asked. */

    /* Configuration requests and provider specs. */
    incomplete_identity = 1, /**< A provider spec with neither name, path nor lib. */
    unknown_key = 2,         /**< A key that names no spec key or field. */
    bad_value = 3,           /**< A value, slot, field or pointer the call does not accept. */
    buffer_too_small = 4,    /**< The caller's buffer is too small; `*needed` says how much. */
    shadowed = 5,            /**< Recorded, but an earlier Consumer default holds the field. */
    already_resolved = 6,    /**< The configuration it targets has already resolved. */

    /** Not an error: the Swap published, but some Consumers Bypass BLASius. */
    swapped_with_bypass = 7,

    /* Swap errors and prepare refusals. The old provider keeps serving. */
    library_not_found = 8,               /**< No library for the provider could be opened. */
    symbol_not_found = 9,                /**< The library opened but does not respond. */
    no_provider = 10,                    /**< No provider is loaded for the index width. */
    unsupported = 11,                    /**< Not supported here (e.g. a named lookup of provider = auto). */
    provider_failure = 12,               /**< The provider library reported an error. */
    isolation_failed = 13,               /**< Provider isolation (prime, rebind, init; ADR 0001) failed. */
    refused_same_names_both_widths = 14, /**< The other width holds the same provider under the same names. */
    refused_openmp_family = 15,          /**< A second LLVM-family OpenMP runtime object cannot share the process. */

    /** Anything else that went wrong inside BLASius (e.g. out of memory). The
     *  call changed nothing. */
    internal_error = 16,

    /** The routine is Unserved: neither the Active provider nor the Baseline
     *  provider serves it, so there is no pointer to return and a call returns
     *  ::BLASIUS_LAPACK_INFO_UNSERVED (blasius_lapack_info.h; ADR 0008). */
    unserved = 17,
};
} // namespace abi
} // namespace blasius

/**
 * @brief A short, static, lower-case name for a status, for logs and messages.
 *
 * @param status The status to name; any value is accepted.
 * @return "ok", "already_resolved", ... for a known value, "unknown" for a
 *         value this library does not know. Never NULL; the string is static
 *         and must not be freed.
 */
extern "C" BLASIUS_API const char* blasius_status_string(::blasius::abi::status status);

// NOLINTEND(performance-enum-size)

#endif /* BLASIUS_ABI_STATUS_HPP */
