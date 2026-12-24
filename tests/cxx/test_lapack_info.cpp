// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_lapack_info.cpp
 * @brief blasius::lapack_info_result, the C++ decode of a LAPACKE `info`.
 *
 * Built twice with -fno-exceptions: as C++20, where blasius::expected is BLASius's own, and as
 * C++23, where it is std::expected when the standard library has it (TEST_CXX_STD is 20 or 23).
 * For `int32_t`, `int64_t` and `long long` and for every kind it checks the branch (a value for
 * `ok` and `numerical`, the error for every failure), the kind, the raw `info`, and that the
 * caller's integer type comes back unchanged.
 */
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <type_traits>

#include "wrapper_test.hpp"

#if !defined(TEST_CXX_STD)
#error "TEST_CXX_STD (20 or 23) is required"
#endif

namespace {

using blasius::lapack_failure;
using blasius::lapack_info_kind;
using blasius::lapack_info_result;
using blasius::lapack_ran;

// The C++ enum mirrors the C one value for value.
static_assert(static_cast<int>(lapack_info_kind::ok) == BLASIUS_LAPACK_INFO_KIND_OK);
static_assert(static_cast<int>(lapack_info_kind::numerical) == BLASIUS_LAPACK_INFO_KIND_NUMERICAL);
static_assert(static_cast<int>(lapack_info_kind::illegal_argument) == BLASIUS_LAPACK_INFO_KIND_ILLEGAL_ARGUMENT);
static_assert(static_cast<int>(lapack_info_kind::out_of_memory) == BLASIUS_LAPACK_INFO_KIND_OUT_OF_MEMORY);
static_assert(static_cast<int>(lapack_info_kind::unserved) == BLASIUS_LAPACK_INFO_KIND_UNSERVED);
static_assert(static_cast<int>(lapack_info_kind::unknown_blasius) == BLASIUS_LAPACK_INFO_KIND_UNKNOWN_BLASIUS);

// Which expected this standard gives.
#if TEST_CXX_STD == 20
static_assert(!BLASIUS_HAS_STD_EXPECTED, "C++20 uses BLASius's own expected");
static_assert(std::is_same_v<decltype(lapack_info_result(0)), blasius::own_expected::expected<lapack_ran<int>, lapack_failure<int>>>);
#elif defined(__cpp_lib_expected) && __cpp_lib_expected >= 202211L
static_assert(BLASIUS_HAS_STD_EXPECTED, "C++23 with library support uses std::expected");
static_assert(std::is_same_v<decltype(lapack_info_result(0)), std::expected<lapack_ran<int>, lapack_failure<int>>>);
#endif

/** @brief The result type for `I` is built from `I` itself: nothing narrows or widens. */
template <class I>
constexpr bool keeps_type = std::is_same_v<decltype(lapack_info_result(I{})), blasius::expected<lapack_ran<I>, lapack_failure<I>>> &&
    noexcept(lapack_info_result(I{}));
static_assert(keeps_type<std::int32_t> && keeps_type<std::int64_t> && keeps_type<long long> && keeps_type<short>);

/** @brief One input and what it must decode to. */
struct Case {
    std::int64_t info;     /**< The raw `info`, narrowed to the width under test. */
    lapack_info_kind kind; /**< The kind it must carry. */
    bool ran;              /**< Whether it is the value (the call ran) rather than the error. */
};

constexpr std::int64_t kBase = BLASIUS_LAPACK_INFO_BASE;

constexpr Case kCases[] = {
    {0,                            lapack_info_kind::ok,               true },
    {1,                            lapack_info_kind::numerical,        true },
    {17,                           lapack_info_kind::numerical,        true },
    {-1,                           lapack_info_kind::illegal_argument, false},
    {-7,                           lapack_info_kind::illegal_argument, false},
    {-1010,                        lapack_info_kind::out_of_memory,    false},
    {-1011,                        lapack_info_kind::out_of_memory,    false},
    {BLASIUS_LAPACK_INFO_UNSERVED, lapack_info_kind::unserved,         false},
    {kBase - 2,                    lapack_info_kind::unknown_blasius,  false},
    {kBase - 0x10000,              lapack_info_kind::unknown_blasius,  false},
    {kBase,                        lapack_info_kind::illegal_argument, false},
    {std::int64_t{INT32_MIN},      lapack_info_kind::illegal_argument, false},
};

/** @brief Every case at integer type `I`: branch, kind, raw `info` and type. */
template <class I>
void check_width(const char* name) {
    for (const Case& c : kCases) {
        const auto info = static_cast<I>(c.info);
        const auto r = lapack_info_result(info);
        CHECK(r.has_value() == c.ran);
        if (r) {
            static_assert(std::is_same_v<decltype(r->info), I>);
            CHECK(r->kind == c.kind && r->info == info);
        } else {
            static_assert(std::is_same_v<decltype(r.error().info), I>);
            CHECK(r.error().kind == c.kind && r.error().info == info);
        }
    }
    std::printf("lapack_info_result<%s>: %zu values decoded\n", name, std::size(kCases));
}

/** @brief The usage the header and docs/FAILURES.md show, on a value standing in for a LAPACKE return. */
int usage(std::int32_t info) {
    auto r = blasius::lapack_info_result(info);
    if (!r) { return -1; }                                             // failed: outputs not meaningful
    if (r->kind == blasius::lapack_info_kind::numerical) { return 1; } // ran, but the maths has an issue
    return 0;
}

} // namespace

int main() {
    check_width<std::int32_t>("int32_t");
    check_width<std::int64_t>("int64_t");
    check_width<long long>("long long");
    // Values only a 64-bit info can hold.
    CHECK(lapack_info_result(std::int64_t{INT64_MIN}).error().kind == lapack_info_kind::illegal_argument);
    CHECK(lapack_info_result(std::int64_t{INT64_MAX})->kind == lapack_info_kind::numerical);
    CHECK(usage(0) == 0 && usage(3) == 1 && usage(-2) == -1 && usage(BLASIUS_LAPACK_INFO_UNSERVED) == -1);
    std::printf("C++%d, blasius::expected is %s\n", TEST_CXX_STD, BLASIUS_HAS_STD_EXPECTED ? "std::expected" : "BLASius's own");
    return 0;
}
