// SPDX-License-Identifier: Apache-2.0
/**
 * @file expected.hpp
 * @brief blasius::expected for the library's own code.
 *
 * The one implementation is the public header blasius/blasius_expected.hpp,
 * which the header-only C++ wrapper also uses: the type is chosen at
 * compile time from `__cpp_lib_expected` (BLASIUS_HAS_STD_EXPECTED), in
 * the inline namespace `blasius::std_expected` or `blasius::own_expected`.
 * Internal code keeps including this name.
 */
#ifndef BLASIUS_UTILS_EXPECTED_HPP
#define BLASIUS_UTILS_EXPECTED_HPP

#include "blasius/blasius_expected.hpp"

#endif // BLASIUS_UTILS_EXPECTED_HPP
