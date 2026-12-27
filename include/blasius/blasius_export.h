/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_export.h
 * @brief BLASIUS_API, the marker on every symbol libblasius exports.
 *
 * libblasius is built with default-hidden visibility, so a function is part
 * of the shared object's ABI only when its declaration carries BLASIUS_API.
 * Keeping the export list explicit is what lets BLASius export only prefixed
 * names (`blasius_cblas_dgemm`, ADR 0002) and keep everything else internal.
 *
 * Two macros, defined by the build rather than by hand, select the spelling:
 * - `BLASIUS_BUILDING`: defined while compiling libblasius itself, so Windows
 *   exports (`dllexport`) rather than imports.
 * - `BLASIUS_STATIC`: defined for a static libblasius, both building and
 *   consuming it. Nothing is exported, so a shared library that links the
 *   static archive does not re-export BLASius's symbols.
 */
#ifndef BLASIUS_EXPORT_H
#define BLASIUS_EXPORT_H

#if defined(__cplusplus) && (defined(_MSVC_LANG) ? _MSVC_LANG : __cplusplus) < 202002L
#error "BLASius needs C++20 or later in C++ code; its C headers also compile as C99 or later"
#endif

#ifdef BLASIUS_DOXYGEN
/**
 * @brief Marks a declaration as part of libblasius's exported ABI.
 *
 * Expands to `__attribute__((visibility("default")))` with GCC and Clang,
 * `__declspec(dllexport)` / `__declspec(dllimport)` on Windows, and nothing
 * for a static libblasius (`BLASIUS_STATIC`) or an unknown compiler.
 */
#define BLASIUS_API
#elif defined(BLASIUS_STATIC)
#define BLASIUS_API
#elif defined(_WIN32) || defined(__CYGWIN__)
#if defined(BLASIUS_BUILDING)
#define BLASIUS_API __declspec(dllexport)
#else
#define BLASIUS_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define BLASIUS_API __attribute__((visibility("default")))
#else
#define BLASIUS_API
#endif

#endif /* BLASIUS_EXPORT_H */
