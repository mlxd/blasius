/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_int.h
 * @brief The two index types, ::blasius_int and ::blasius_int64, for C and C++.
 *
 * Every other type of BLASius's own C API is defined in C++ under abi/ and
 * the C headers are generated from it. These two stay
 * hand-written because a Consumer may respell ::blasius_int64 with the
 * `BLASIUS_INT64` macro, a preprocessor switch that both languages must see
 * and that no C++ declaration can carry into a generated header. abi/types.hpp
 * and the generated blasius_types.h both include this header.
 */
#ifndef BLASIUS_INT_H
#define BLASIUS_INT_H

#ifdef __cplusplus
#include <cstdint>
#else
#include <stdint.h>
#endif

/*
 * C has no `using`, so the C branch spells the aliases with `typedef`. Doxygen
 * reads the C branch, which carries the documentation for both.
 */
#ifdef __cplusplus
using blasius_int = int;
#ifdef BLASIUS_INT64
using blasius_int64 = BLASIUS_INT64;
#else
using blasius_int64 = std::int64_t;
#endif
static_assert(sizeof(blasius_int64) == 8 && static_cast<blasius_int64>(-1) < 0, "BLASIUS_INT64 must be a signed 64-bit integer type");
#else
/** @brief The LP64 index type: `int`, what a 32-bit-index provider takes. */
typedef int blasius_int;
#ifdef BLASIUS_INT64
typedef BLASIUS_INT64 blasius_int64;
#else
/**
 * @brief The ILP64 index type: `int64_t` unless the Consumer chooses another
 *        spelling.
 *
 * A Consumer whose other headers spell the 64-bit index differently (e.g.
 * `long long` against a stock lapacke.h) defines `BLASIUS_INT64` before
 * including any BLASius header, so both headers agree on one type:
 * @code
 * #define BLASIUS_INT64 long long
 * #include <blasius/blasius.h>
 * @endcode
 * Only a signed 64-bit type is accepted; a static assertion fires otherwise.
 */
typedef int64_t blasius_int64;
#endif
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
/* NOLINTNEXTLINE(readability-implicit-bool-conversion): C11 _Static_assert takes an integer constant expression */
_Static_assert(sizeof(blasius_int64) == 8 && ((blasius_int64)-1) < 0, "BLASIUS_INT64 must be a signed 64-bit integer type");
#else
/* Pre-C11: a negative array size is the static assert. */
typedef char blasius_int64_must_be_signed_64_bit_[(sizeof(blasius_int64) == 8 && ((blasius_int64)-1) < 0) ? 1 : -1];
#endif
#endif

#endif /* BLASIUS_INT_H */
