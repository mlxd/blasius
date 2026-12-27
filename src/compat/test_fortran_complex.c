/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_fortran_complex.c
 * @brief The Fortran entry points with a COMPLEX result, called as a gfortran or Flang program calls
 *        them: the twelve of libblasius, and the plain names of BLASius::fortran.
 *
 * The declarations are what C has for a Fortran COMPLEX function, `float _Complex` and `double _Complex`.
 * The providers are the two fixtures of src/mgr/test_fortran_names_provider.c, one per width. They
 * store values that show each argument arrived, and tell one routine from another.
 */
#include <complex.h>
#include <stdint.h>
#include <stdio.h>

#include "blasius/blasius_config.h"

#if !defined(FORTRAN_PROVIDER_1) || !defined(FORTRAN_PROVIDER_2)
#error "FORTRAN_PROVIDER_1 / FORTRAN_PROVIDER_2 must name the fixture libraries"
#endif

/* One routine under its four names: 32-bit integers, 64-bit ones, and both again in the archive. */
#define DECLARE_DOT(Complex, name)                                                                                       \
    extern Complex blasius_##name##_(const int32_t*, const Complex*, const int32_t*, const Complex*, const int32_t*);    \
    extern Complex blasius_##name##_64_(const int64_t*, const Complex*, const int64_t*, const Complex*, const int64_t*); \
    extern Complex name##_(const int32_t*, const Complex*, const int32_t*, const Complex*, const int32_t*);              \
    extern Complex name##_64_(const int64_t*, const Complex*, const int64_t*, const Complex*, const int64_t*);
#define DECLARE_DIVIDE(Complex, name)                                    \
    extern Complex blasius_##name##_(const Complex*, const Complex*);    \
    extern Complex blasius_##name##_64_(const Complex*, const Complex*); \
    extern Complex name##_(const Complex*, const Complex*);              \
    extern Complex name##_64_(const Complex*, const Complex*);

DECLARE_DOT(float _Complex, cdotc)
DECLARE_DOT(float _Complex, cdotu)
DECLARE_DOT(double _Complex, zdotc)
DECLARE_DOT(double _Complex, zdotu)
DECLARE_DIVIDE(float _Complex, cladiv)
DECLARE_DIVIDE(double _Complex, zladiv)

static int failures = 0;

/** @brief Names the function on stderr when its result isn't the expected one. */
static void expect(const char* name, double _Complex got, double _Complex expected) {
    if (got != expected) {
        (void)fputs(name, stderr);
        (void)fputs(": wrong result\n", stderr);
        ++failures;
    }
}

/* n = 3, incx = 2, incy = 5, x = (1, 2), y = (3, 4). The fixtures store (tag * n, incx * Re x + incy * Im y)
 * for a dot product, and (tag + Re x, Im x + Re y + Im y) for a quotient. The tag is 1 for 32-bit
 * integers and 2 for 64-bit ones. `sign` is -1 for the unconjugated products. */
#define CHECK_DOT(prefix, name, sign, x, y)                                                          \
    expect(#prefix #name "_", prefix##name##_(&n, x, &incx, y, &incy), ((sign) * 3.0) + (22.0 * I)); \
    expect(#prefix #name "_64_", prefix##name##_64_(&n64, x, &incx64, y, &incy64), ((sign) * 6.0) + (22.0 * I))
#define CHECK_DIVIDE(prefix, name, x, y)                               \
    expect(#prefix #name "_", prefix##name##_(x, y), 2.0 + (9.0 * I)); \
    expect(#prefix #name "_64_", prefix##name##_64_(x, y), 3.0 + (9.0 * I))
#define CHECK_ALL(prefix)                     \
    CHECK_DOT(prefix, cdotc, 1.0, &cx, &cy);  \
    CHECK_DOT(prefix, cdotu, -1.0, &cx, &cy); \
    CHECK_DOT(prefix, zdotc, 1.0, &zx, &zy);  \
    CHECK_DOT(prefix, zdotu, -1.0, &zx, &zy); \
    CHECK_DIVIDE(prefix, cladiv, &cx, &cy);   \
    CHECK_DIVIDE(prefix, zladiv, &zx, &zy)

int main(void) {
    const blasius_provider_spec lp64 = {.path = FORTRAN_PROVIDER_1, .prefix = "fxn_"};
    const blasius_provider_spec ilp64 = {.path = FORTRAN_PROVIDER_2, .prefix = "fxn_", .suffix = "64_"};
    if (blasius_set_provider(BLASIUS_DENSE_LP64, &lp64) != BLASIUS_STATUS_OK ||
        blasius_set_provider(BLASIUS_DENSE_ILP64, &ilp64) != BLASIUS_STATUS_OK) {
        (void)fputs("the fixture providers did not load\n", stderr);
        return 1;
    }
    const int32_t n = 3;
    const int32_t incx = 2;
    const int32_t incy = 5;
    const int64_t n64 = 3;
    const int64_t incx64 = 2;
    const int64_t incy64 = 5;
    const float _Complex cx = 1.0F + (2.0F * I);
    const float _Complex cy = 3.0F + (4.0F * I);
    const double _Complex zx = 1.0 + (2.0 * I);
    const double _Complex zy = 3.0 + (4.0 * I);
    CHECK_ALL(blasius_);
    CHECK_ALL();
    return failures == 0 ? 0 : 1;
}
