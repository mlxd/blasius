/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pp_common.h
 * @brief Shared by the load-pipeline fixtures.
 *
 * Every fake provider is built with
 *
 * -fsemantic-interposition and default visibility, so each by-name call goes
 * through the PLT/GOT and can be captured, as in a real provider.
 *
 *   FX_TAG  distinguishes copies: a correct call returns FX_TAG * 1000 + n.
 *   FX_INT  the index type: int (LP64) or long long (ILP64).
 */
#ifndef PP_COMMON_H
#define PP_COMMON_H
/** @brief Exported and never inlined, so each call goes through a relocation. */
#define FX_API __attribute__((visibility("default"), noinline))
/** @brief The value a fixture's routines report (default 1), so a result says which object answered. */
#ifndef FX_TAG
#define FX_TAG 1
#endif
/** @brief The fixture's integer type (default int; a build sets it for the other width). */
#ifndef FX_INT
#define FX_INT int
#endif
#endif
