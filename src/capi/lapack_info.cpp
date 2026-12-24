// SPDX-License-Identifier: Apache-2.0
/**
 * @file lapack_info.cpp
 * @brief The decode helpers and classifier for the LAPACKE `info` band BLASius reserves
 *        (include/blasius/blasius_lapack_info.h; ADR 0008).
 *
 * All three take `int64_t`, so one set serves both widths: an LP64 `info`
 * widens losslessly, and an ILP64 routine returns the band value
 * sign-extended. blasius_lapack_info_classify() is the one
 * source of truth for the band that the C++ wrapper's lapack_info_result
 * decodes through.
 */
#include <cstdint>

#include "blasius/blasius_lapack_info.h"
#include "blasius/blasius_status.h"

namespace {

/** @brief How many values below BLASIUS_LAPACK_INFO_BASE BLASius owns. */
constexpr std::int64_t kBandSize = 0x10000;

/** @brief Whether `info` is in [BASE - kBandSize, BASE - 1]. */
constexpr bool inBand(std::int64_t info) {
    return info < BLASIUS_LAPACK_INFO_BASE && info >= std::int64_t{BLASIUS_LAPACK_INFO_BASE} - kBandSize;
}

static_assert(inBand(BLASIUS_LAPACK_INFO_UNSERVED));
static_assert(!inBand(BLASIUS_LAPACK_INFO_BASE) && !inBand(0) && !inBand(-1010) && !inBand(-1011));
static_assert(!inBand(std::int64_t{BLASIUS_LAPACK_INFO_BASE} - kBandSize - 1));

/** @brief netlib's LAPACK_WORK_MEMORY_ERROR (lapacke.h): a work buffer could not be allocated. */
constexpr std::int64_t kWorkMemoryError = -1010;
/** @brief netlib's LAPACK_TRANSPOSE_MEMORY_ERROR (lapacke.h): a transpose buffer could not be allocated. */
constexpr std::int64_t kTransposeMemoryError = -1011;

/** @brief blasius_lapack_info_classify(), as a constant expression so the table below is checked at build time. */
constexpr blasius_lapack_info_kind classify(std::int64_t info) {
    if (info == 0) { return BLASIUS_LAPACK_INFO_KIND_OK; }
    if (info > 0) { return BLASIUS_LAPACK_INFO_KIND_NUMERICAL; }
    if (inBand(info)) {
        return info == BLASIUS_LAPACK_INFO_UNSERVED ? BLASIUS_LAPACK_INFO_KIND_UNSERVED : BLASIUS_LAPACK_INFO_KIND_UNKNOWN_BLASIUS;
    }
    if (info == kWorkMemoryError || info == kTransposeMemoryError) { return BLASIUS_LAPACK_INFO_KIND_OUT_OF_MEMORY; }
    return BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT; // -i, a NaN at argument i, or a vendor's own negative code
}

static_assert(classify(0) == BLASIUS_LAPACK_INFO_KIND_OK && classify(1) == BLASIUS_LAPACK_INFO_KIND_NUMERICAL);
static_assert(classify(-1) == BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT && classify(-1010) == BLASIUS_LAPACK_INFO_KIND_OUT_OF_MEMORY);
static_assert(classify(BLASIUS_LAPACK_INFO_UNSERVED) == BLASIUS_LAPACK_INFO_KIND_UNSERVED);
static_assert(classify(std::int64_t{BLASIUS_LAPACK_INFO_BASE} - kBandSize) == BLASIUS_LAPACK_INFO_KIND_UNKNOWN_BLASIUS);

} // namespace

extern "C" {

int blasius_lapack_info_is_blasius(int64_t info) { return inBand(info) ? 1 : 0; }

blasius_status blasius_lapack_info_status(int64_t info) {
    if (!inBand(info)) { return BLASIUS_STATUS_OK; }
    if (info == BLASIUS_LAPACK_INFO_UNSERVED) { return BLASIUS_STATUS_UNSERVED; }
    return BLASIUS_STATUS_INTERNAL_ERROR; // in the band, but no code this version assigns
}

blasius_lapack_info_kind blasius_lapack_info_classify(int64_t info) { return classify(info); }

} // extern "C"
