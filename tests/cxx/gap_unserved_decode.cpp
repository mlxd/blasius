// SPDX-License-Identifier: Apache-2.0
/**
 * @file gap_unserved_decode.cpp
 * @brief blasius::lapack_info_result on real Unserved returns; see
 *        gap_unserved_decode.hpp for why this is its own translation unit.
 */
#include "gap_unserved_decode.hpp"

#include <catch2/catch_test_macros.hpp>
#include <type_traits>

#include "blasius/blasius.hpp"

namespace {

/** @brief The check, at either width: the error branch, kind unserved, the raw value and type kept. */
template <class Int>
void requireUnserved(Int info) {
    const auto decoded = blasius::lapack_info_result(info);
    static_assert(std::is_same_v<decltype(decoded.error().info), Int>);
    REQUIRE_FALSE(decoded.has_value());
    REQUIRE(decoded.error().kind == blasius::lapack_info_kind::unserved);
    REQUIRE(decoded.error().info == info);
}

} // namespace

void requireWrapperDecodesUnserved(blasius_int info) { requireUnserved(info); }

void requireWrapperDecodesUnserved(blasius_int64 info) { requireUnserved(info); }
