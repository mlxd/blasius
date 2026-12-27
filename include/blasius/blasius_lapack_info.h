/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_lapack_info.h
 * @brief The LAPACKE `info` values BLASius reserves, and how to decode them.
 *
 * A LAPACKE routine reports through its `lapack_int` return, `info`:
 * - `info < 0`: **the call failed**, and its outputs are not meaningful. `-i`
 *   means argument `i` is illegal, or held a NaN when the NaN check is on;
 *   netlib's `-1010` (`LAPACK_WORK_MEMORY_ERROR`) and `-1011`
 *   (`LAPACK_TRANSPOSE_MEMORY_ERROR`) mean a work or transpose buffer could
 *   not be allocated.
 * - `info == 0`: the call succeeded and the maths was clean.
 * - `info > 0`: the call succeeded, but the maths or the input data has an
 *   issue (a singular factor, no convergence...). The value is an index whose
 *   meaning depends on the routine.
 *
 * BLASius adds one case of its own: an **Unserved routine**, which neither
 * the Active provider nor the Baseline provider serves (GLOSSARY.md; ADR
 * 0008). Such a call runs nothing and returns
 * ::BLASIUS_LAPACK_INFO_UNSERVED instead of aborting.
 *
 * **The band.** BLASius owns the 64K values below ::BLASIUS_LAPACK_INFO_BASE,
 * `BASE - 1` down to `BASE - 0x10000`. `BASE` is `-0x42530000` (`'B''S'`),
 * which fits a 32-bit `lapack_int`, so one band serves both widths; an ILP64
 * routine returns the same value sign-extended. It sits far from netlib's
 * codes, so neither netlib nor a netlib-derived vendor LAPACKE collides with it.
 *
 * **Outputs untouched.** An Unserved call reads and writes no argument: every
 * output buffer holds exactly what it held before the call, never a partial
 * result. BLASius logs one Error per routine, width and provider pair, so a
 * caller that ignores `info` still sees it.
 *
 * The codes are an additive enum: later minors may add members inside the
 * band. Decode with blasius_lapack_info_classify(), which sorts any `info`
 * into a ::blasius_lapack_info_kind, or with
 * blasius_lapack_info_is_blasius() and blasius_lapack_info_status(), rather
 * than comparing ranges by hand. Valid C and C++; the C++ wrapper's
 * `blasius::lapack_info_result` decodes through the same classifier.
 *
 * @code
 * lapack_int info = LAPACKE_dgesvxx(...);
 * switch (blasius_lapack_info_classify(info)) {
 * case BLASIUS_LAPACK_INFO_KIND_OK: break;
 * case BLASIUS_LAPACK_INFO_KIND_NUMERICAL: break; // it ran: the routine's docs say what info > 0 means
 * default: // it failed, and the outputs are not meaningful
 *     fprintf(stderr, "dgesvxx failed: info %ld\n", (long)info);
 * }
 * @endcode
 */
/* Generated from abi/lapack_info.hpp by tools/gen_c_headers.py: do not edit (docs/DEVELOPMENT.md). */
#ifndef BLASIUS_LAPACK_INFO_H
#define BLASIUS_LAPACK_INFO_H

#include <stdint.h>

#include "blasius_export.h"
#include "blasius_status.h"

#ifdef __cplusplus
#include "abi/c_enumerator.hpp"
#include "abi/lapack_info.hpp"

constexpr int BLASIUS_LAPACK_INFO_BASE = ::blasius::abi::lapack_info_base;
using blasius_lapack_info = ::blasius::abi::lapack_info;
constexpr ::blasius::abi::c_enumerator<blasius_lapack_info> BLASIUS_LAPACK_INFO_UNSERVED(blasius_lapack_info::unserved);
using blasius_lapack_info_kind = ::blasius::abi::lapack_info_kind;
constexpr ::blasius::abi::c_enumerator<blasius_lapack_info_kind> BLASIUS_LAPACK_INFO_KIND_OK(blasius_lapack_info_kind::ok);
constexpr ::blasius::abi::c_enumerator<blasius_lapack_info_kind> BLASIUS_LAPACK_INFO_KIND_NUMERICAL(blasius_lapack_info_kind::numerical);
constexpr ::blasius::abi::c_enumerator<blasius_lapack_info_kind>
    BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT(blasius_lapack_info_kind::illegal_argument);
constexpr ::blasius::abi::c_enumerator<blasius_lapack_info_kind>
    BLASIUS_LAPACK_INFO_KIND_OUT_OF_MEMORY(blasius_lapack_info_kind::out_of_memory);
constexpr ::blasius::abi::c_enumerator<blasius_lapack_info_kind> BLASIUS_LAPACK_INFO_KIND_UNSERVED(blasius_lapack_info_kind::unserved);
constexpr ::blasius::abi::c_enumerator<blasius_lapack_info_kind>
    BLASIUS_LAPACK_INFO_KIND_UNKNOWN_BLASIUS(blasius_lapack_info_kind::unknown_blasius);
#else

/**
 * @brief The top of the reserved band: BLASius owns the 64K `info` values
 *        below it. `BASE` itself is not a code.
 */
enum { BLASIUS_LAPACK_INFO_BASE = -0x42530000 };

/**
 * @brief The `info` values BLASius returns from a LAPACKE routine, all inside
 *        the reserved band. Additive: members may be added at any 0.N minor.
 */
typedef enum blasius_lapack_info {
    /** The routine is Unserved: no provider ran it, and no argument was read or written. */
    BLASIUS_LAPACK_INFO_UNSERVED = -0x42530001,
} blasius_lapack_info;

/**
 * @brief Whether `info` lies in the band BLASius reserves.
 *
 * @param info A LAPACKE return value at either width (an LP64 `info` widens losslessly).
 * @return 1 for a value from `BLASIUS_LAPACK_INFO_BASE - 0x10000` to `BLASIUS_LAPACK_INFO_BASE - 1`,
 *         0 for anything else, including every netlib and provider code.
 */
BLASIUS_API int blasius_lapack_info_is_blasius(int64_t info);

/**
 * @brief The ::blasius_status a band value stands for.
 *
 * @param info A LAPACKE return value at either width.
 * @return ::BLASIUS_STATUS_UNSERVED for ::BLASIUS_LAPACK_INFO_UNSERVED;
 *         ::BLASIUS_STATUS_INTERNAL_ERROR for a band value this version does
 *         not assign (none is returned by it); ::BLASIUS_STATUS_OK for any
 *         value outside the band, which is the routine's own `info` to read.
 */
BLASIUS_API blasius_status blasius_lapack_info_status(int64_t info);

/**
 * @brief What a LAPACKE `info` means, as blasius_lapack_info_classify() sorts it.
 *
 * `OK` and `NUMERICAL` mean the call ran; every other kind means it failed and its outputs are
 * not meaningful. The kinds are closed over the meaning, not the routine: a `NUMERICAL` `info`
 * is still an index whose meaning depends on the routine, and the raw `info` tells `-1010`
 * from `-1011` and gives the position of an illegal argument.
 *
 * Additive: members may be added at any 0.N minor, so an exhaustive `switch` without
 * `default:` may start to warn.
 */
typedef enum blasius_lapack_info_kind {
    /** `0`: the call succeeded and the maths was clean. */
    BLASIUS_LAPACK_INFO_KIND_OK = 0,
    /** `> 0`: the call ran, but the maths or the input data has an issue (singular, not
     *  converged...); `info` is an index whose meaning depends on the routine. */
    BLASIUS_LAPACK_INFO_KIND_NUMERICAL = 1,
    /** Negative, outside the band and not `-1010`/`-1011`: argument `-info` is illegal, or held
     *  a NaN that the NaN check found. A vendor's unrecognised negative value lands here too. */
    BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT = 2,
    /** `-1010` (`LAPACK_WORK_MEMORY_ERROR`) or `-1011` (`LAPACK_TRANSPOSE_MEMORY_ERROR`): a work
     *  or transpose buffer could not be allocated. */
    BLASIUS_LAPACK_INFO_KIND_OUT_OF_MEMORY = 3,
    /** ::BLASIUS_LAPACK_INFO_UNSERVED: no provider ran the call, and no argument was touched. */
    BLASIUS_LAPACK_INFO_KIND_UNSERVED = 4,
    /** A value in the BLASius band that this version does not assign (a later minor's code). */
    BLASIUS_LAPACK_INFO_KIND_UNKNOWN_BLASIUS = 5,
} blasius_lapack_info_kind;

/**
 * @brief Sort a LAPACKE `info` into a ::blasius_lapack_info_kind.
 *
 * In order: `0` is `OK`; a positive value is `NUMERICAL`; a value in the band (the test of
 * blasius_lapack_info_is_blasius()) is `UNSERVED` for ::BLASIUS_LAPACK_INFO_UNSERVED and
 * `UNKNOWN_BLASIUS` for any other; `-1010` and `-1011` are `OUT_OF_MEMORY`; any other negative
 * value, `INT64_MIN` included, is `ILLEGAL_ARGUMENT`. Pure and thread-safe; needs no provider.
 *
 * @param info A LAPACKE return value at either width (an LP64 `info` widens losslessly).
 * @return The kind; always one of the ::blasius_lapack_info_kind members.
 */
BLASIUS_API blasius_lapack_info_kind blasius_lapack_info_classify(int64_t info);

#endif

#endif /* BLASIUS_LAPACK_INFO_H */
