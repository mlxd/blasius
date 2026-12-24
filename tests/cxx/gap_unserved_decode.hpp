// SPDX-License-Identifier: Apache-2.0
/**
 * @file gap_unserved_decode.hpp
 * @brief The C++ wrapper's half of the Unserved end-to-end check in src/mgr/test_gap.cpp.
 *
 * blasius.hpp declares public names (`blasius::status`, `blasius::binding`, ...) that clash with
 * the internal ones test_gap.cpp uses, so the wrapper decode lives in its own translation unit,
 * gap_unserved_decode.cpp, linked into blasius_gap_tests, and test_gap.cpp hands it each real
 * Unserved return. Like the other wrapper tests it sits under tests/cxx.
 */
#ifndef BLASIUS_TESTS_CXX_GAP_UNSERVED_DECODE_HPP
#define BLASIUS_TESTS_CXX_GAP_UNSERVED_DECODE_HPP

#include "blasius/blasius_types.h"

/**
 * @brief REQUIRE that blasius::lapack_info_result decodes an LP64 `info` as the error
 *        lapack_info_kind::unserved, with the raw value and its `blasius_int` type kept.
 * @param info The return of a real Unserved LP64 LAPACKE call.
 */
void requireWrapperDecodesUnserved(blasius_int info);

/**
 * @brief The same for an ILP64 `info`, whose type `blasius_int64` must come back unchanged.
 * @param info The return of a real Unserved ILP64 LAPACKE call.
 */
void requireWrapperDecodesUnserved(blasius_int64 info);

#endif // BLASIUS_TESTS_CXX_GAP_UNSERVED_DECODE_HPP
