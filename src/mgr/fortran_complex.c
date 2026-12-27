/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file fortran_complex.c
 * @brief The Fortran entry points with a COMPLEX result: `cdotc`, `cdotu`, `zdotc`, `zdotu`, `cladiv` and
 *        `zladiv`, in both widths.
 *
 * gfortran and Flang return COMPLEX as C returns `float _Complex`, and COMPLEX*16 as `double _Complex`.
 * Those types are part of C and not of C++, so these twelve are in C and the others in fortran_stubs.cpp.
 * A struct of two members comes back in the same registers on x86_64 and aarch64, but no standard says
 * so, and on 32-bit x86 it doesn't.
 *
 * Each calls its C++ half (fortran_complex.h), which stores the provider's result at an address. The
 * result starts as zero, for a routine that stores nothing.
 */
#include "fortran_complex.h"

#include <stdint.h>

#include "blasius/blasius_export.h"

/* Macros, because only the preprocessor can make a function's name. `suffix` is the width's: _ or _64_. */
#define BLASIUS_FORTRAN_DOT(Complex, name, suffix, Int)                                                                  \
    BLASIUS_API extern Complex blasius_##name##suffix(const Int* n, const Complex* x, const Int* incx, const Complex* y, \
                                                      const Int* incy) {                                                 \
        Complex result = 0;                                                                                              \
        blasius_detail_##name##suffix(*n, x, *incx, y, *incy, &result);                                                  \
        return result;                                                                                                   \
    }
#define BLASIUS_FORTRAN_DIVIDE(Complex, name, suffix)                                       \
    BLASIUS_API extern Complex blasius_##name##suffix(const Complex* x, const Complex* y) { \
        Complex result = 0;                                                                 \
        blasius_detail_##name##suffix(x, y, &result);                                       \
        return result;                                                                      \
    }

BLASIUS_FORTRAN_DOT(float _Complex, cdotc, _, int32_t)
BLASIUS_FORTRAN_DOT(float _Complex, cdotu, _, int32_t)
BLASIUS_FORTRAN_DOT(double _Complex, zdotc, _, int32_t)
BLASIUS_FORTRAN_DOT(double _Complex, zdotu, _, int32_t)
BLASIUS_FORTRAN_DIVIDE(float _Complex, cladiv, _)
BLASIUS_FORTRAN_DIVIDE(double _Complex, zladiv, _)

BLASIUS_FORTRAN_DOT(float _Complex, cdotc, _64_, int64_t)
BLASIUS_FORTRAN_DOT(float _Complex, cdotu, _64_, int64_t)
BLASIUS_FORTRAN_DOT(double _Complex, zdotc, _64_, int64_t)
BLASIUS_FORTRAN_DOT(double _Complex, zdotu, _64_, int64_t)
BLASIUS_FORTRAN_DIVIDE(float _Complex, cladiv, _64_)
BLASIUS_FORTRAN_DIVIDE(double _Complex, zladiv, _64_)
