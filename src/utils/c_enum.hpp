// SPDX-License-Identifier: Apache-2.0
/**
 * @file c_enum.hpp
 * @brief Read a C enum argument as the integer the C caller passed.
 *
 * A C caller may pass any int where a public C enum (`blasius_slot`, `blasius_width`, a
 * `blasius_provider_spec` field, ...) is declared: in C an enum is just an int. Without a fixed
 * underlying type, the same enum in C++ holds only the values of the smallest bit-field that
 * holds every enumerator, and reading an object of that type holding anything else is undefined
 * behaviour. UBSan's `-fsanitize=enum` reports such a read, and a compiler may assume it never
 * happens (`-fstrict-enums`) and drop the very range check that should reject the value.
 *
 * Every public C enum has the fixed underlying type `int` under C++ (it is the C++
 * definition, an `enum class … : int`), so every int is a valid value and that read is defined. The C layer still
 * reads each C enum argument with c_value() and range-checks the int: the check states the
 * contract (any int in, `BAD_VALUE` for a non-member) without leaning on the enum's declaration,
 * and only a value it accepted becomes an internal enum.
 */
#ifndef BLASIUS_UTILS_C_ENUM_HPP
#define BLASIUS_UTILS_C_ENUM_HPP

#include <bit>
#include <type_traits>

namespace blasius {

/**
 * @brief The int a C caller stored in @p e, read without loading @p e as the enum.
 *
 * Takes a reference: passing the enum by value would itself read it. A C enum is int-sized, and
 * the C standard makes its enumerators ints, so the int is exactly what the caller passed.
 */
template <class E>
    requires std::is_enum_v<E>
[[nodiscard]] constexpr int c_value(const E& e) noexcept {
    static_assert(sizeof(E) == sizeof(int), "a C enum argument is an int");
    return std::bit_cast<int>(e);
}

} // namespace blasius

#endif // BLASIUS_UTILS_C_ENUM_HPP
