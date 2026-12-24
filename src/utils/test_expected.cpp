// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_expected.cpp
 * @brief blasius::expected: the same assertions against whichever type the build selected
 *        (std::expected, or BLASius's own).
 *
 * Built once at the project's standard and, when that is C++23, once more at
 * C++20 so both types run here.
 */
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>

#include "expected.hpp"

// The CMake probe and the header agree: the probe runs the header's own test.
#ifdef BLASIUS_TEST_EXPECT_STD_EXPECTED
static_assert(BLASIUS_HAS_STD_EXPECTED == BLASIUS_TEST_EXPECT_STD_EXPECTED,
              "the configure-time probe and expected.hpp chose different types");
#endif

using blasius::expected;
using blasius::unexpect;
using blasius::unexpected;

namespace {

enum class err : std::uint8_t { none, bad, worse };

/** @brief @p v / 2, or an error for an odd @p v. */
expected<int, err> half(int v) {
    if (v % 2 != 0) { return unexpected(err::bad); }
    return v / 2;
}

/** @brief Nothing, or an error when @p v is not positive. */
expected<void, err> check_positive(int v) {
    if (v <= 0) { return unexpected(err::worse); }
    return {};
}

} // namespace

TEST_CASE("The implementation is the one the feature-test macro selects", "[expected]") {
#if BLASIUS_HAS_STD_EXPECTED
    STATIC_CHECK(std::is_same_v<expected<int, err>, std::expected<int, err>>);
    STATIC_CHECK(std::is_same_v<unexpected<err>, std::unexpected<err>>);
#else
    STATIC_CHECK(std::is_same_v<expected<int, err>, blasius::own_expected::expected<int, err>>);
#endif
    SUCCEED("BLASIUS_HAS_STD_EXPECTED == " << BLASIUS_HAS_STD_EXPECTED);
}

TEST_CASE("A value", "[expected]") {
    const expected<int, err> e = 42;
    CHECK(e.has_value());
    CHECK(static_cast<bool>(e));
    CHECK(*e == 42);
    CHECK(e.value() == 42);
    CHECK(e.value_or(7) == 42);
    CHECK(e == 42);
    CHECK_FALSE(e == unexpected(err::bad));

    expected<std::string, err> s{std::in_place, 3, 'x'};
    CHECK(s->size() == 3);
    CHECK(*s == "xxx");
    s->push_back('y');
    CHECK(s.value() == "xxxy");

    const expected<int, err> d{};
    CHECK(d.has_value());
    CHECK(*d == 0);
}

TEST_CASE("An error", "[expected]") {
    const expected<int, err> e = unexpected(err::bad);
    CHECK_FALSE(e.has_value());
    CHECK_FALSE(static_cast<bool>(e));
    CHECK(e.error() == err::bad);
    CHECK(e.value_or(7) == 7);
    CHECK(e == unexpected(err::bad));
    CHECK_FALSE(e == unexpected(err::worse));
    CHECK_FALSE(e == 0);

    const expected<std::string, std::string> u{unexpect, "why"};
    CHECK(u.error() == "why");
    CHECK(u.value_or("fallback") == "fallback");

    CHECK(half(3).error() == err::bad);
    CHECK(*half(4) == 2);
}

TEST_CASE("Copy, move and assignment switch alternatives", "[expected]") {
    expected<std::string, err> a = std::string("value");
    expected<std::string, err> b = unexpected(err::bad);

    expected<std::string, err> c = a;
    CHECK(*c == "value");
    c = b;
    REQUIRE_FALSE(c.has_value());
    CHECK(c.error() == err::bad);
    c = a;
    REQUIRE(c.has_value());
    CHECK(*c == "value");
    c = unexpected(err::worse);
    CHECK(c.error() == err::worse);
    c = std::string("again");
    CHECK(*c == "again");

    expected<std::string, err> m = std::move(a);
    CHECK(*m == "value");
    CHECK(c != b);
}

TEST_CASE("expected<void, E>", "[expected]") {
    expected<void, err> ok;
    CHECK(ok.has_value());
    CHECK(static_cast<bool>(ok));
    ok.value(); // does nothing on success
    *ok;

    expected<void, err> bad = unexpected(err::bad);
    CHECK_FALSE(bad.has_value());
    CHECK(bad.error() == err::bad);
    CHECK(bad == unexpected(err::bad));
    CHECK(bad != ok);

    ok = bad;
    CHECK(ok.error() == err::bad);
    ok.emplace();
    CHECK(ok.has_value());
    bad = expected<void, err>{};
    CHECK(bad.has_value());

    CHECK(check_positive(1).has_value());
    CHECK(check_positive(0).error() == err::worse);

    const expected<void, err> in_place{std::in_place};
    CHECK(in_place.has_value());
}

TEST_CASE("and_then chains on a value and passes an error through", "[expected][monadic]") {
    CHECK(half(8).and_then(half).and_then(half) == 1);
    CHECK(half(8).and_then(half).and_then(half).and_then(half).error() == err::bad);
    CHECK(half(3)
              .and_then([](int) -> expected<int, err> {
                  FAIL("not called on an error");
                  return 0;
              })
              .error() == err::bad);

    // To a different value type, and to void.
    const auto text = half(8).and_then([](int v) -> expected<std::string, err> { return std::to_string(v); });
    CHECK(*text == "4");
    CHECK(half(8).and_then(check_positive).has_value());
    CHECK(half(0).and_then(check_positive).error() == err::worse);

    // From void.
    int calls = 0;
    const auto r = check_positive(1).and_then([&]() -> expected<int, err> {
        ++calls;
        return 5;
    });
    CHECK(*r == 5);
    CHECK(check_positive(-1)
              .and_then([&]() -> expected<int, err> {
                  ++calls;
                  return 5;
              })
              .error() == err::worse);
    CHECK(calls == 1);
}

TEST_CASE("transform maps a value and passes an error through", "[expected][monadic]") {
    CHECK(half(8).transform([](int v) { return v * 10; }) == 40);
    CHECK(half(3).transform([](int v) { return v * 10; }).error() == err::bad);

    const auto s = half(8).transform([](int v) { return std::string(static_cast<std::size_t>(v), 'z'); });
    STATIC_CHECK(std::is_same_v<std::remove_cvref_t<decltype(s)>, expected<std::string, err>>);
    CHECK(*s == "zzzz");

    int seen = 0;
    const auto v = half(8).transform([&](int x) { seen = x; });
    STATIC_CHECK(std::is_same_v<std::remove_cvref_t<decltype(v)>, expected<void, err>>);
    CHECK(v.has_value());
    CHECK(seen == 4);

    CHECK(check_positive(1).transform([] { return 9; }) == 9);
    CHECK(check_positive(0).transform([] { return 9; }).error() == err::worse);
}

TEST_CASE("or_else recovers from an error and passes a value through", "[expected][monadic]") {
    const auto recover = [](err e) -> expected<int, err> {
        if (e == err::bad) { return -1; }
        return unexpected(e);
    };
    CHECK(half(4).or_else(recover) == 2);
    CHECK(half(3).or_else(recover) == -1);
    const expected<int, err> worse = unexpected(err::worse);
    CHECK(worse.or_else(recover).error() == err::worse);

    CHECK(check_positive(0).or_else([](err) -> expected<void, err> { return {}; }).has_value());
    CHECK(check_positive(1).or_else([](err) -> expected<void, err> { return unexpected(err::bad); }).has_value());
}

TEST_CASE("transform_error maps an error and passes a value through", "[expected][monadic]") {
    const auto name = [](err e) { return e == err::bad ? std::string("bad") : std::string("other"); };
    const auto a = half(3).transform_error(name);
    STATIC_CHECK(std::is_same_v<std::remove_cvref_t<decltype(a)>, expected<int, std::string>>);
    CHECK(a.error() == "bad");
    CHECK(half(4).transform_error(name) == 2);

    const auto v = check_positive(0).transform_error(name);
    STATIC_CHECK(std::is_same_v<std::remove_cvref_t<decltype(v)>, expected<void, std::string>>);
    CHECK(v.error() == "other");
    CHECK(check_positive(1).transform_error(name).has_value());
}

TEST_CASE("A move-only value", "[expected][move-only]") {
    using ptr = std::unique_ptr<int>;
    STATIC_CHECK_FALSE(std::is_copy_constructible_v<expected<ptr, err>>);
    STATIC_CHECK(std::is_move_constructible_v<expected<ptr, err>>);

    const auto make = [](int v) -> expected<ptr, err> {
        if (v < 0) { return unexpected(err::bad); }
        return std::make_unique<int>(v);
    };
    expected<ptr, err> e = make(5);
    REQUIRE(e.has_value());
    CHECK(**e == 5);

    expected<ptr, err> moved = std::move(e);
    REQUIRE(moved.has_value());
    CHECK(**moved == 5);

    ptr owned = std::move(moved).value();
    CHECK(*owned == 5);

    // Monadic operations on an rvalue move the value along.
    const auto doubled = make(3).and_then([](ptr p) -> expected<ptr, err> {
        *p *= 2;
        return p;
    });
    CHECK(**doubled == 6);
    const auto read = make(4).transform([](ptr p) { return *p + 1; });
    CHECK(*read == 5);
    CHECK(make(-1).transform([](ptr p) { return *p; }).error() == err::bad);

    ptr fallback = make(-1).value_or(std::make_unique<int>(11));
    CHECK(*fallback == 11);

    expected<ptr, err> target = unexpected(err::worse);
    target = make(8);
    CHECK(**target == 8);
}

TEST_CASE("A move-only error", "[expected][move-only]") {
    using ptr = std::unique_ptr<int>;
    expected<int, ptr> e{unexpect, std::make_unique<int>(3)};
    REQUIRE_FALSE(e.has_value());
    CHECK(*e.error() == 3);
    const auto mapped = std::move(e).transform_error([](ptr p) { return *p * 2; });
    CHECK(mapped.error() == 6);

    expected<void, ptr> v{unexpect, std::make_unique<int>(4)};
    const auto r = std::move(v).or_else([](ptr p) -> expected<void, ptr> {
        if (*p == 4) { return {}; }
        return unexpected(std::move(p));
    });
    CHECK(r.has_value());
}
