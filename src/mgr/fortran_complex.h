/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file fortran_complex.h
 * @brief The C++ half of the Fortran entry points with a COMPLEX result, as the C half calls it.
 *
 * A Fortran function returns COMPLEX as C returns `float _Complex`, a type that standard C++ doesn't have.
 * So fortran_complex.c defines the entry points and returns the result. Each calls its function here,
 * which finds the provider's routine and stores the result at an address (fortran_stubs.cpp).
 * An address needs no complex type. Both files include this header, so their signatures can't drift apart.
 *
 * `x`, `y` and `result` are the addresses of complex numbers: two REAL parts each, the real one first.
 * Both halves are in libblasius, which exports none of these.
 */
#ifndef BLASIUS_MGR_FORTRAN_COMPLEX_H
#define BLASIUS_MGR_FORTRAN_COMPLEX_H

#ifdef __cplusplus
#include <cstdint>
extern "C" {
#else
#include <stdint.h>
#endif

/* The dot products, conjugated (c) and not (u). */
void blasius_detail_cdotc_(int32_t n, const void* x, int32_t incx, const void* y, int32_t incy, void* result);
void blasius_detail_cdotu_(int32_t n, const void* x, int32_t incx, const void* y, int32_t incy, void* result);
void blasius_detail_zdotc_(int32_t n, const void* x, int32_t incx, const void* y, int32_t incy, void* result);
void blasius_detail_zdotu_(int32_t n, const void* x, int32_t incx, const void* y, int32_t incy, void* result);
void blasius_detail_cdotc_64_(int64_t n, const void* x, int64_t incx, const void* y, int64_t incy, void* result);
void blasius_detail_cdotu_64_(int64_t n, const void* x, int64_t incx, const void* y, int64_t incy, void* result);
void blasius_detail_zdotc_64_(int64_t n, const void* x, int64_t incx, const void* y, int64_t incy, void* result);
void blasius_detail_zdotu_64_(int64_t n, const void* x, int64_t incx, const void* y, int64_t incy, void* result);

/* x / y. */
void blasius_detail_cladiv_(const void* x, const void* y, void* result);
void blasius_detail_zladiv_(const void* x, const void* y, void* result);
void blasius_detail_cladiv_64_(const void* x, const void* y, void* result);
void blasius_detail_zladiv_64_(const void* x, const void* y, void* result);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* BLASIUS_MGR_FORTRAN_COMPLEX_H */
