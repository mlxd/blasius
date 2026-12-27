/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_types.h
 * @brief The plain C types BLASius's public prototypes use in place of each
 *        provider's own typedefs.
 *
 * Every provider's cblas.h and lapacke.h spells its integer, complex and
 * callback types its own way (`lapack_int`, `MKL_INT`, `lapack_complex_double`,
 * `LAPACK_D_SELECT2`). BLASius must declare one prototype per routine that is
 * ABI-compatible with all of them, so the generated routine tables
 * (cblas_functions.inc, lapacke_functions.inc) use the types below and include
 * no provider header.
 *
 * ABI notes:
 * - ::blasius_complex_float and ::blasius_complex_double have the layout of C99
 *   `float _Complex` and `double _Complex` (and of LAPACKE's
 *   `lapack_complex_*`): two packed floats, or two packed doubles. On the SysV
 *   x86-64 and AArch64 ABIs they are also passed and returned alike. Other ABIs
 *   can return a struct differently, 32-bit x86 for one, so the Fortran entry
 *   points return `float _Complex` and `double _Complex` themselves.
 * - ::blasius_select_fn stands in for every `LAPACK_?_SELECT*` callback type:
 *   all data and function pointers share one register class on the supported
 *   ABIs, so one pointer type passes any of them.
 */
/* Generated from abi/types.hpp by tools/gen_c_headers.py: do not edit (docs/DEVELOPMENT.md). */
#ifndef BLASIUS_TYPES_H
#define BLASIUS_TYPES_H

#include "blasius_int.h"

#ifdef __cplusplus
#include "abi/types.hpp"

using blasius_complex_float = ::blasius::abi::complex_float;
using blasius_complex_double = ::blasius::abi::complex_double;
using blasius_select_fn = ::blasius::abi::select_fn;
#else

/** @brief A single-precision complex value, laid out as `float _Complex`. */
typedef struct blasius_complex_float {
    float real; /**< The real part. */
    float imag; /**< The imaginary part. */
} blasius_complex_float;

/** @brief A double-precision complex value, laid out as `double _Complex`. */
typedef struct blasius_complex_double {
    double real; /**< The real part. */
    double imag; /**< The imaginary part. */
} blasius_complex_double;

/**
 * @brief The one pointer type for LAPACKE's eigenvalue-selection callbacks.
 *
 * Cast the routine-specific callback (`LAPACK_D_SELECT2`, ...) to it when
 * calling through BLASius; the provider receives the same pointer.
 */
typedef void (*blasius_select_fn)(void);

#endif

#endif /* BLASIUS_TYPES_H */
