// SPDX-License-Identifier: Apache-2.0
/**
 * @file missing_routine.cpp
 * @brief The ends of a call no provider serves (missing_routine.hpp): an
 *        Unserved routine, and a Gap that `on_missing = abort` refuses.
 *
 * Each logs an Error naming the routine, the width and the providers asked.
 * An Unserved LAPACK routine with an `info` return or argument then reports
 * BLASIUS_LAPACK_INFO_UNSERVED through its stub; the rest flush the log and
 * abort, because a CBLAS call or a float-returning LAPACKE call has no status
 * to return.
 */
#include "missing_routine.hpp"

#include <cstdlib>

#include "blasius/blasius_lapack_info.h"
#include "logging.hpp"
#include "registry.hpp"

namespace blasius::detail {

namespace {

/** @brief "lp64" or "ilp64", for the message. */
const char* widthName(config::IndexWidth width) { return width == config::IndexWidth::ILP64 ? "ilp64" : "lp64"; }

/** @brief A provider name for the message, or a note that none could be opened. */
std::string_view orNone(std::string_view name) { return name.empty() ? std::string_view{"<none could be opened>"} : name; }

/** @brief An Unserved call, and a Gap that on_missing=abort refuses: neither is served. */
LogFields fieldsOf(const MissingRoutine& miss) {
    return {
        .event = BLASIUS_LOG_EVENT_UNSERVED,
        .slot = denseSlot(miss.width == config::IndexWidth::ILP64),
        .routine = miss.routine,
        .provider = miss.active_provider,
        .baseline = miss.baseline_provider,
    };
}

/**
 * @brief The configuration that would serve an Unserved routine: a Baseline provider
 *        that has it, or, in a build without one, the Shipped baseline.
 */
std::string_view toServeIt(config::IndexWidth width) {
    if (providers::hasShippedBaseline(width)) {
        return "; to serve it, set baseline= (BLASIUS_DENSE_BASELINE, or dense.baseline in blasius.toml) to a provider that has it";
    }
    return "; to serve it, set baseline= (BLASIUS_DENSE_BASELINE, or dense.baseline in blasius.toml) to a provider that has it, "
           "or build BLASius with its Shipped baseline (this build has BLASIUS_BASELINE_LINK=none)";
}

} // namespace

void logUnserved(const MissingRoutine& miss, UnservedReport how) {
    const bool returned = how == UnservedReport::Returned;
    log(LogLevel::Error, fieldsOf(miss), "routine '", miss.routine, "' (", widthName(miss.width),
        ") is unserved: missing from the active provider '", miss.active_provider, "' and from the baseline provider '",
        orNone(miss.baseline_provider), "'; it ", returned ? "returns" : "sets INFO to", " BLASIUS_LAPACK_INFO_UNSERVED (",
        static_cast<int>(BLASIUS_LAPACK_INFO_UNSERVED), ") and reads and writes no ", returned ? "argument" : "other argument",
        " (logged once)");
}

void abortOnUnserved(const MissingRoutine& miss, UnservedAbort why) {
    if (why == UnservedAbort::OnMissingAbort) {
        log(LogLevel::Error, fieldsOf(miss), "cannot dispatch '", miss.routine, "' (", widthName(miss.width),
            "): missing from the active provider '", miss.active_provider, "' and from the baseline provider '",
            orNone(miss.baseline_provider), "', and on_missing=abort");
    } else {
        log(LogLevel::Error, fieldsOf(miss), "cannot dispatch '", miss.routine, "' (", widthName(miss.width),
            "): missing from the active provider '", miss.active_provider, "' and from the baseline provider '",
            orNone(miss.baseline_provider), "', and ",
            why == UnservedAbort::FortranUnservedAbort ? "fortran.unserved=abort" : "it has no info to report that through",
            toServeIt(miss.width));
    }
    flushLogsBeforeAbort();
    std::abort();
}

void abortOnGap(const MissingRoutine& miss) {
    log(LogLevel::Error, fieldsOf(miss), "cannot dispatch '", miss.routine, "' (", widthName(miss.width),
        "): missing from the active provider '", miss.active_provider, "' and on_missing=abort, so the baseline provider '",
        orNone(miss.baseline_provider), "' is not consulted");
    flushLogsBeforeAbort();
    std::abort();
}

} // namespace blasius::detail
