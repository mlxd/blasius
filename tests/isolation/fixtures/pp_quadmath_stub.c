/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pp_quadmath_stub.c
 * @brief Stand-in for libquadmath.so.0 (built under that name, see CMakeLists.txt): an empty
 *        library that a fake provider lists in its DT_NEEDED, so the licence-silence test needs no
 *        LGPL code.
 *
 * Not the real libquadmath.
 */

/** @brief The library's one symbol, so it links as a shared object. */
int pp_quadmath_stub(void) { return 0; }
