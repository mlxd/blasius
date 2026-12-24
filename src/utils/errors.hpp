// SPDX-License-Identifier: Apache-2.0
/**
 * @file errors.hpp
 * @brief Unified status/result types for BLASius internals.
 *
 * The CBLAS API surface itself offers no error channel, so these types
 * serve the management layer (provider loading, symbol resolution) and
 * are surfaced to users through logging (logging.hpp) and, for
 * unrecoverable dispatch failures, process abort.
 */
#ifndef BLASIUS_UTILS_ERRORS_HPP
#define BLASIUS_UTILS_ERRORS_HPP

#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>

#include "expected.hpp"

namespace blasius {

/** @brief Outcome of a management-layer operation. */
enum class Status : std::uint8_t {
    Ok,              /**< the operation succeeded */
    LibraryNotFound, /**< provider library could not be opened */
    SymbolNotFound,  /**< provider library lacks the requested symbol */
    NoProvider,      /**< no provider loaded for the requested index width */
    InvalidConfig,   /**< configuration incomplete (e.g. empty lib path) */
    Unsupported,     /**< operation not supported by this provider/configuration */
    ProviderFailure, /**< a provider library reported an error */
    /**
     * @brief Not an error: the Swap published, but a scan found Consumers whose standard-name
     *        references at the Swapped width Bypass BLASius (the Consumer scan in
     *        consumer_scan.hpp).
     */
    SwappedWithBypass,
    /**
     * @brief Swap prepare refused a provider whose other index width is already prepared from a
     *        different object exporting the same names (AOCL, plain OpenBLAS).
     *
     * One object serving both widths under distinct names is fine.
     */
    RefusedSameNamesBothWidths,
    /**
     * @brief Swap prepare refused a provider served by a second LLVM-family OpenMP runtime object
     *        (LLVM libomp or Intel libiomp5, any two distinct copies), which cannot share the process
     *        with the one already serving a provider or started. Named for the
     *        pair it first covered; the status value is unchanged.
     */
    RefusedOpenMpFamily,
    /** @brief Provider isolation (prime, rebind or init) failed at Swap prepare. */
    IsolationFailed,
    /**
     * @brief A lookup of an Unserved routine: neither the Active provider nor the Baseline
     *        provider serves it, so there is no pointer (ADR 0008).
     */
    Unserved,
};

/** @brief Human-readable name for a Status value. */
constexpr const char* to_string(Status s) {
    switch (s) {
        case Status::Ok: return "ok";
        case Status::LibraryNotFound: return "library not found";
        case Status::SymbolNotFound: return "symbol not found";
        case Status::NoProvider: return "no provider loaded";
        case Status::InvalidConfig: return "invalid configuration";
        case Status::Unsupported: return "unsupported operation";
        case Status::ProviderFailure: return "provider failure";
        case Status::SwappedWithBypass: return "swapped with bypass";
        case Status::RefusedSameNamesBothWidths: return "refused: same provider in both widths with the same names";
        case Status::RefusedOpenMpFamily: return "refused: a second LLVM-family OpenMP runtime";
        case Status::IsolationFailed: return "provider isolation failed";
        case Status::Unserved: return "unserved: no provider serves the routine";
    }
    return "unknown status";
}

/**
 * @brief True when the operation succeeded.
 *
 * A Swap that published while some Consumers Bypass BLASius succeeded too.
 */
constexpr bool ok(Status s) { return s == Status::Ok || s == Status::SwappedWithBypass; }

/**
 * @brief Why a management-layer operation failed: the Status, and a message when the failure has
 *        more to say than the Status does.
 *
 * The error type of `expected<T, Failure>`, where the failing step knows more than a Status (a
 * prepare step names what it refused and why; slotInfo() reports it). The C ABI keeps only the
 * `status`.
 */
struct Failure {
    Status status{Status::InvalidConfig}; /**< the cause; never Ok or SwappedWithBypass */
    std::string detail;                   /**< what went wrong, for logs and slotInfo(); may be empty */
};

/** @brief An error result carrying @p status and, optionally, a message: `return fail(Status::NoProvider);`. */
inline unexpected<Failure> fail(Status status, std::string detail = {}) {
    return unexpected<Failure>{
        Failure{.status = status, .detail = std::move(detail)}
    };
}

/** @brief The result of a step that can fail with a Failure and returns nothing. */
using Outcome = expected<void, Failure>;

/** @brief What a Swap that published did, for the caller's Status (Ok or SwappedWithBypass). */
enum class Published : std::uint8_t {
    Clean,      /**< published; no Consumer Bypasses BLASius at this width */
    WithBypass, /**< published, but a Consumer's standard-name references Bypass BLASius (the scan in consumer_scan.hpp) */
};

/** @brief The result of a Swap: what it published, or why it did not. */
using SwapResult = expected<Published, Failure>;

/** @brief The Status a Swap's result stands for: Ok, SwappedWithBypass, or the failure's cause. */
constexpr Status toStatus(const SwapResult& r) {
    if (!r) { return r.error().status; }
    return *r == Published::WithBypass ? Status::SwappedWithBypass : Status::Ok;
}

/** @brief The Status a result with no value stands for: Ok, or the error's cause. */
template <class E>
constexpr Status toStatus(const expected<void, E>& r) {
    if (r) { return Status::Ok; }
    if constexpr (std::is_same_v<E, Failure>) {
        return r.error().status;
    } else {
        return r.error();
    }
}

} // namespace blasius

#endif // BLASIUS_UTILS_ERRORS_HPP
