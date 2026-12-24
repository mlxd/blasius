/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file lapacke_mangling.h
 * @brief The mangling header the stock LAPACKE headers expect from their own build (netlib
 *        generates it with CMake): plain lower-case names with a trailing underscore.
 *
 * Only the header tests use it, to include a stock lapacke.h.
 */
#ifndef LAPACK_HEADER_INCLUDED
#define LAPACK_HEADER_INCLUDED
#define LAPACK_GLOBAL(lcname, UCNAME) lcname##_
#define LAPACK_NAME(lcname, UCNAME)   lcname##_
#endif
