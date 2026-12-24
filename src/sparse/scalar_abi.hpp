// SPDX-License-Identifier: Apache-2.0
/**
 * @file scalar_abi.hpp
 * @brief How a vendor's C interface takes a scalar by value.
 *
 * A complex one is a struct of two numbers there, whose calling convention `std::complex` need not
 * share.
 */
#ifndef BLASIUS_SPARSE_SCALAR_ABI_HPP
#define BLASIUS_SPARSE_SCALAR_ABI_HPP
#include <bit>
#include <complex>

namespace blasius::sparse {

/** @brief `MKL_Complex8`, `aoclsparse_double_complex` and their like. */
template <class Real>
struct ComplexStruct {
    Real real;
    Real imag;
};

/** @brief How C takes a scalar of type @p T. */
template <class T>
struct ByValue {
    using type = T; /**< a real scalar is passed as it is */
};
/** @brief How C takes a complex scalar. */
template <class Real>
struct ByValue<std::complex<Real>> {
    using type = ComplexStruct<Real>; /**< the C struct */
};

/** @brief The scalar @p p points to, as C takes it. */
template <class T>
ByValue<T>::type byValue(const void* p) {
    return std::bit_cast<typename ByValue<T>::type>(*static_cast<const T*>(p));
}

} // namespace blasius::sparse

#endif // BLASIUS_SPARSE_SCALAR_ABI_HPP
