// SPDX-License-Identifier: Apache-2.0
/**
 * @file missing_routine.hpp
 * @brief What happens when a call reaches a routine no provider serves.
 *
 * Both ends of the Gap policy (ADR 0008) end here: an Unserved routine (the
 * routine is in neither the Active provider nor the Baseline provider, or the
 * Active provider is the Baseline provider) and a Gap hit under
 * `on_missing=abort`. An Unserved LAPACKE routine that returns `lapack_int`
 * gets its typed stub instead (unserved_stubs.hpp) and is logged here once, and
 * so does a Fortran one with an INFO argument unless `fortran.unserved=abort`;
 * everything else aborts here. Each end is one
 * function, so the symbol-table code that calls them stays the same when what
 * they say changes.
 */
#ifndef BLASIUS_MGR_MISSING_ROUTINE_HPP
#define BLASIUS_MGR_MISSING_ROUTINE_HPP
#include <cstdint>
#include <string_view>

#include "provider_config.hpp"

namespace blasius::detail {

/** @brief A routine call that no provider is going to serve. */
struct MissingRoutine {
    std::string_view routine;         /**< canonical base name, e.g. `cblas_drotmg` */
    config::IndexWidth width;         /**< Slot the call was made on */
    std::string_view active_provider; /**< library path of the Active provider */
    /**
     * @brief Library path of the Baseline provider that was (or would have been) tried; empty when
     *        none could be opened.
     */
    std::string_view baseline_provider;
};

/** @brief Why an Unserved call aborts rather than reporting BLASIUS_LAPACK_INFO_UNSERVED. */
enum class UnservedAbort : std::uint8_t {
    NoInfoChannel,        /**< a CBLAS routine, a Fortran one with no INFO, or a LAPACKE one that returns a float, `void` or `int` */
    OnMissingAbort,       /**< `on_missing=abort`, which aborts every Unserved call */
    FortranUnservedAbort, /**< `fortran.unserved=abort`, for a Fortran routine that has an INFO argument */
};

/** @brief How an Unserved call that does not abort reports BLASIUS_LAPACK_INFO_UNSERVED. */
enum class UnservedReport : std::uint8_t {
    Returned,     /**< a LAPACKE routine: as its result */
    InfoArgument, /**< a Fortran routine: in its INFO argument */
};

/**
 * @brief An Unserved LAPACK call that reports BLASIUS_LAPACK_INFO_UNSERVED: logs at Error,
 *        naming both providers and the value.
 *
 * Called once per routine, width and Active provider, by the caller that stores the routine's stub.
 */
void logUnserved(const MissingRoutine& miss, UnservedReport how);

/**
 * @brief An Unserved call that does not report a status: logs at Error, naming both providers and,
 *        unless `on_missing=abort` is the reason, the configuration to change (`baseline=`, or the
 *        Shipped baseline build setting), then abort()s.
 */
[[noreturn]] void abortOnUnserved(const MissingRoutine& miss, UnservedAbort why);

/**
 * @brief A Gap hit with `on_missing=abort`: the Baseline provider is deliberately not consulted.
 *
 * Logs at Error, naming both providers, then abort()s.
 */
[[noreturn]] void abortOnGap(const MissingRoutine& miss);

} // namespace blasius::detail

#endif // BLASIUS_MGR_MISSING_ROUTINE_HPP
