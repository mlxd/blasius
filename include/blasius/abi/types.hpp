/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file abi/types.hpp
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
#ifndef BLASIUS_ABI_TYPES_HPP
#define BLASIUS_ABI_TYPES_HPP

#include "../blasius_int.h"

namespace blasius::abi {
extern "C" {
/** @brief A single-precision complex value, laid out as `float _Complex`. */
struct complex_float {
    float real; /**< The real part. */
    float imag; /**< The imaginary part. */
};

/** @brief A double-precision complex value, laid out as `double _Complex`. */
struct complex_double {
    double real; /**< The real part. */
    double imag; /**< The imaginary part. */
};

/**
 * @brief The one pointer type for LAPACKE's eigenvalue-selection callbacks.
 *
 * Cast the routine-specific callback (`LAPACK_D_SELECT2`, ...) to it when
 * calling through BLASius; the provider receives the same pointer.
 */
using select_fn = void (*)();
} // extern "C"
} // namespace blasius::abi

#endif /* BLASIUS_ABI_TYPES_HPP */
