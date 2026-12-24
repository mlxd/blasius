/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file abi/c_enumerator.hpp
 * @brief How a C enumerator name reads under C++: ::blasius::abi::c_enumerator.
 *
 * BLASius's enums are defined in C++ as `enum class … : int` (include/blasius/abi/),
 * and under C++ the generated C headers make the C names refer to them:
 * `blasius_status` is `blasius::abi::status`. A C enumerator name such as `BLASIUS_STATUS_OK`
 * must still read as it does in C, where an enumerator is an `int`: C++ code that includes the C
 * headers compares a LAPACKE `info` with `BLASIUS_LAPACK_INFO_UNSERVED`, or indexes an array with
 * `BLASIUS_WIDTH_LP64`. A scoped enumerator converts to nothing, so the C headers spell each C
 * enumerator under C++ as a constant of this type instead: it converts to its enum (so
 * `blasius_status st = BLASIUS_STATUS_OK;`, a `case` label, or an argument of an entry point) and
 * to `int` (as in C), and two of them compare with `==`. The C++ names (`blasius::status::ok`)
 * stay scoped.
 *
 * C++11, like every header a C++ reader of the C headers sees.
 */
#ifndef BLASIUS_ABI_C_ENUMERATOR_HPP
#define BLASIUS_ABI_C_ENUMERATOR_HPP

// NOLINTNEXTLINE(modernize-concat-nested-namespaces): C++11, the floor for C++ readers of the C headers
namespace blasius {
namespace abi {

/**
 * @brief A C enumerator name under C++: one value of enum @p E that also converts to `int`.
 * @tparam E The `enum class … : int` the enumerator belongs to.
 */
template <class E>
struct c_enumerator {
    E value; /**< The enumerator. */

    /**
     * @brief The C enumerator name for @p v.
     * @param v The enumerator.
     */
    constexpr explicit c_enumerator(E v) noexcept : value(v) {}

    /** @brief The enumerator as its enum, as a C enumerator converts to its enum type. @return The value. */
    // NOLINTNEXTLINE(google-explicit-constructor,hicpp-explicit-conversions): implicit, as in C
    constexpr operator E() const noexcept { return value; }

    /** @brief The enumerator as an `int`, as a C enumerator is one. @return The value as an `int`. */
    // NOLINTNEXTLINE(google-explicit-constructor,hicpp-explicit-conversions): implicit, as in C
    constexpr operator int() const noexcept { return static_cast<int>(value); }

    /**
     * @brief Whether two C enumerator names have the same value.
     * @param a One name.
     * @param b The other.
     * @return `a.value == b.value`.
     */
    friend constexpr bool operator==(c_enumerator a, c_enumerator b) noexcept { return a.value == b.value; }

    /**
     * @brief Whether two C enumerator names differ.
     * @param a One name.
     * @param b The other.
     * @return `a.value != b.value`.
     */
    friend constexpr bool operator!=(c_enumerator a, c_enumerator b) noexcept { return a.value != b.value; }
};

} // namespace abi
} // namespace blasius

#endif /* BLASIUS_ABI_C_ENUMERATOR_HPP */
