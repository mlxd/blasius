// SPDX-License-Identifier: Apache-2.0
/**
 * @file compiler.hpp
 * @brief The compiler-portability macros the library shares: one definition each.
 *
 * These stay macros because no language feature does the job: a Clang-only attribute that GCC
 * would warn about, and a builtin that has to be evaluated in the calling function's own frame.
 */
#ifndef BLASIUS_UTILS_COMPILER_HPP
#define BLASIUS_UTILS_COMPILER_HPP

/**
 * @def BLASIUS_NO_SANITIZE_FUNCTION
 * @brief Switch Clang's function-type check (UBSan `function`) off for the function it precedes.
 *
 * For a call through a pointer whose type differs from the target's only in a type name, with the
 * same layout and calling convention: a C log sink's record type, an Adapter called through the
 * stub's signature, or a provider's Fortran routine called with the CBLAS Adapter's type spelling
 * (FortranFn in cblas_adapter_support.hpp). Nothing on other compilers: GCC has no such check, and spelling the attribute
 * as `[[clang::no_sanitize]]` would draw `-Wattributes` from it.
 */
#ifdef __clang__
#define BLASIUS_NO_SANITIZE_FUNCTION __attribute__((no_sanitize("function")))
#else
#define BLASIUS_NO_SANITIZE_FUNCTION
#endif

/**
 * @def BLASIUS_RETURN_ADDRESS
 * @brief The return address of the function this expands in: its caller's code, which the
 *        resolver attributes a setting to (resolver.hpp).
 *
 * Use it in the exported function itself, never in a helper that could be inlined into one: a
 * helper would read the wrong frame, which is why this is not a function. Null where the compiler
 * has no `__builtin_return_address`.
 */
#if defined(__GNUC__) || defined(__clang__)
#define BLASIUS_RETURN_ADDRESS() __builtin_extract_return_addr(__builtin_return_address(0))
#else
#define BLASIUS_RETURN_ADDRESS() nullptr
#endif

#endif // BLASIUS_UTILS_COMPILER_HPP
