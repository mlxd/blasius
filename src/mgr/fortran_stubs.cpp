// SPDX-License-Identifier: Apache-2.0
/**
 * @file fortran_stubs.cpp
 * @brief The C++ half of the Fortran entry points: the trampolines' target lookup, and the
 *        functions with a COMPLEX result.
 *
 * Built only where fortran_trampolines.cpp is.
 */
#include <cstdint>
#include <type_traits>

#include "blasius/blasius_types.h"
#include "stub_dispatch.hpp"

using blasius::config::IndexWidth;
using blasius::detail::DenseRoutine;
using blasius::detail::FortranRoutine;
using blasius::detail::ProviderFn;
using blasius::detail::stubTarget;

namespace {

/** @brief A width's INTEGER. */
template <IndexWidth W>
using FortranInt = std::conditional_t<W == IndexWidth::LP64, std::int32_t, std::int64_t>;

/**
 * @brief A dot product with a COMPLEX result, through the CBLAS routine that writes the result to
 *        an address.
 *
 * How a Fortran function returns COMPLEX depends on the compiler (`fortran_returns` in a provider's
 * preset). The entry points offer one convention, gfortran's and Flang's: in registers, as C returns
 * its `_Complex` types and a struct of two floating-point members. The CBLAS form is the same for
 * every provider, and the CBLAS route already calls each provider's Fortran function by that
 * provider's convention when it has no CBLAS.
 */
template <IndexWidth W, DenseRoutine R, class Complex>
Complex dot(const FortranInt<W>* n, const Complex* x, const FortranInt<W>* incx, const Complex* y, const FortranInt<W>* incy) {
    using Int = FortranInt<W>;
    using Sig = void(const Int, const void*, const Int, const void*, const Int, void*);
    Complex result{};
    ProviderFn<Sig>{reinterpret_cast<Sig*>(stubTarget(W, R))}(*n, x, *incx, y, *incy, &result);
    return result;
}

/**
 * @brief x / y through the provider's ?LADIV subroutine for the matching REAL type, which stores the
 *        two parts of the quotient.
 *
 * The reference's CLADIV and ZLADIV do the same, and a subroutine has no return convention.
 */
template <IndexWidth W, FortranRoutine R, class Complex>
Complex divide(const Complex* x, const Complex* y) {
    using Real = decltype(Complex::real);
    using Sig = void(const Real*, const Real*, const Real*, const Real*, Real*, Real*);
    Complex result{};
    ProviderFn<Sig>{reinterpret_cast<Sig*>(stubTarget(W, R))}(&x->real, &x->imag, &y->real, &y->imag, &result.real, &result.imag);
    return result;
}

} // namespace

extern "C" {

/**
 * @brief The Active provider's routine for a trampoline's code: twice the routine's index, plus one
 *        for 64-bit integers.
 *
 * Its only caller is the trampolines' shared tail (fortran_trampolines.cpp), which a compiler does
 * not see; hence `used`. noexcept, because nothing may unwind into Fortran.
 */
[[gnu::used, gnu::visibility("hidden")]] void* blasius_detail_fortran_target(std::uint32_t code) noexcept {
    return stubTarget((code & 1U) == 0 ? IndexWidth::LP64 : IndexWidth::ILP64, static_cast<FortranRoutine>(code >> 1U));
}

// One COMPLEX dot product, both widths.
#define BLASIUS_FORTRAN_DOT(name, Complex)                                                                                        \
    BLASIUS_API Complex blasius_##name##_(const std::int32_t* n, const Complex* x, const std::int32_t* incx, const Complex* y,    \
                                          const std::int32_t* incy) {                                                             \
        return dot<IndexWidth::LP64, DenseRoutine::cblas_##name##_sub>(n, x, incx, y, incy);                                      \
    }                                                                                                                             \
    BLASIUS_API Complex blasius_##name##_64_(const std::int64_t* n, const Complex* x, const std::int64_t* incx, const Complex* y, \
                                             const std::int64_t* incy) {                                                          \
        return dot<IndexWidth::ILP64, DenseRoutine::cblas_##name##_sub>(n, x, incx, y, incy);                                     \
    }

BLASIUS_FORTRAN_DOT(cdotc, blasius_complex_float)
BLASIUS_FORTRAN_DOT(cdotu, blasius_complex_float)
BLASIUS_FORTRAN_DOT(zdotc, blasius_complex_double)
BLASIUS_FORTRAN_DOT(zdotu, blasius_complex_double)

#undef BLASIUS_FORTRAN_DOT

BLASIUS_API blasius_complex_float blasius_cladiv_(const blasius_complex_float* x, const blasius_complex_float* y) {
    return divide<IndexWidth::LP64, FortranRoutine::sladiv>(x, y);
}
BLASIUS_API blasius_complex_float blasius_cladiv_64_(const blasius_complex_float* x, const blasius_complex_float* y) {
    return divide<IndexWidth::ILP64, FortranRoutine::sladiv>(x, y);
}
BLASIUS_API blasius_complex_double blasius_zladiv_(const blasius_complex_double* x, const blasius_complex_double* y) {
    return divide<IndexWidth::LP64, FortranRoutine::dladiv>(x, y);
}
BLASIUS_API blasius_complex_double blasius_zladiv_64_(const blasius_complex_double* x, const blasius_complex_double* y) {
    return divide<IndexWidth::ILP64, FortranRoutine::dladiv>(x, y);
}

} // extern "C"
