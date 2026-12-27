// SPDX-License-Identifier: Apache-2.0
/**
 * @file blasius_expected.hpp
 * @brief blasius::expected: a value or an error, chosen at compile time.
 *
 * A BLASius C++ function that can fail returns `expected<T, E>` (a T,
 * or an E saying why not) instead of a status plus out-parameters. That
 * holds inside the library and in the header-only C++ wrapper
 * (blasius/blasius.hpp), whose error type is `blasius::status`. The C
 * ABI keeps `blasius_status`: the C layer turns `.error()` into a
 * status at the boundary (src/capi/).
 *
 * Which type this is depends only on the standard library of the
 * translation unit that includes it, never on anything checked at run
 * time:
 *
 * - With `std::expected` and its monadic operations
 *   (`__cpp_lib_expected >= 202211L`, so C++23), `blasius::expected`,
 *   `unexpected`, `unexpect_t` and `unexpect` are the `std` ones and
 *   BLASIUS_HAS_STD_EXPECTED is 1.
 * - Otherwise (C++20, or a C++23 compiler over an older standard
 *   library), this header defines a minimal type with the same names
 *   and BLASIUS_HAS_STD_EXPECTED is 0. It covers what BLASius uses:
 *   construction from a value or an `unexpected`, `has_value`,
 *   `operator bool`, `*`, `->`, `value`, `error`, `value_or`,
 *   `and_then`, `transform`, `or_else`, `transform_error`, and
 *   `expected<void, E>`. It is written from the C++23 specification
 *   ([expected]) and behaves the same for that subset, except that it
 *   never throws: `value()` on an error is a programming error and
 *   stops the process instead of throwing `bad_expected_access`.
 *
 * Each choice lives in its own inline namespace (`blasius::std_expected`
 * or `blasius::own_expected`), so two translation units that choose
 * differently name different types and can not silently break the
 * one-definition rule. Do not declare a name inside either inline
 * namespace that also exists directly in `blasius`: lookups of it
 * become ambiguous (helpers live in `expected_detail`).
 *
 * Public, C++20 or later, and usable under -fno-exceptions. The library
 * includes it through src/utils/expected.hpp.
 *
 * @code
 * blasius::expected<int, blasius::status> parse_count(std::string_view s);
 *
 * auto doubled = parse_count("21").transform([](int n) { return 2 * n; });
 * if (!doubled) { return doubled.error(); }
 * @endcode
 */
#ifndef BLASIUS_EXPECTED_HPP
#define BLASIUS_EXPECTED_HPP

#include <version>

#ifdef BLASIUS_DOXYGEN
/**
 * @brief 1 when `blasius::expected` is `std::expected`, 0 when it is
 *        BLASius's own type. Decided by `__cpp_lib_expected`.
 */
#define BLASIUS_HAS_STD_EXPECTED 0
#elif defined(__cpp_lib_expected) && __cpp_lib_expected >= 202211L
#define BLASIUS_HAS_STD_EXPECTED 1
#else
#define BLASIUS_HAS_STD_EXPECTED 0
#endif

#if BLASIUS_HAS_STD_EXPECTED

#include <expected>

namespace blasius::inline std_expected {

using std::expected;
using std::unexpect;
using std::unexpect_t;
using std::unexpected;

} // namespace blasius::inline std_expected

#else // !BLASIUS_HAS_STD_EXPECTED

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <memory>
#include <type_traits>
#include <utility>

namespace blasius::inline own_expected {

template <class E>
class unexpected;
template <class T, class E>
class expected;

/** @brief Tag selecting the error alternative in a constructor. */
struct unexpect_t {
    /** @brief The tag; explicit, so `{}` never converts to it. */
    explicit unexpect_t() = default;
};
/** @brief The tag value: `expected<T, E>(blasius::unexpect, args...)`. */
inline constexpr unexpect_t unexpect{};

namespace expected_detail {

/** @brief Whether a type is an `unexpected<E>`. */
template <class>
inline constexpr bool is_unexpected = false;
/** @brief Whether a type is an `unexpected<E>`: yes. */
template <class E>
inline constexpr bool is_unexpected<unexpected<E>> = true;

/** @brief Whether a type is an `expected<T, E>`. */
template <class>
inline constexpr bool is_expected = false;
/** @brief Whether a type is an `expected<T, E>`: yes. */
template <class T, class E>
inline constexpr bool is_expected<expected<T, E>> = true;

/**
 * @brief An error type: a complete object type that is not an array, cv-qualified, or an
 *        unexpected.
 */
template <class E>
inline constexpr bool valid_error =
    std::is_object_v<E> && !std::is_array_v<E> && !std::is_const_v<E> && !std::is_volatile_v<E> && !is_unexpected<E>;

/**
 * @brief value() on an error: a programming error, reported and fatal in
 *        every build type.
 * @param what What was accessed, for the message.
 */
[[noreturn]] inline void bad_access(const char* what) noexcept {
    // Without an allocation: this is the abort path.
    (void)std::fputs("blasius::expected: ", stderr);
    (void)std::fputs(what, stderr);
    (void)std::fputs("\n", stderr);
    std::abort();
}

} // namespace expected_detail

// ----------------------------------------------------------- unexpected ----

/** @brief An error value, to construct or compare an expected's error alternative. */
template <class E>
class unexpected {
    static_assert(expected_detail::valid_error<E>, "unexpected<E>: E must be a non-array, non-cv object type that is not an unexpected");

  public:
    /**
     * @brief Hold `e` as the error.
     * @param e The error value.
     */
    template <class Err = E>
        requires(!std::is_same_v<std::remove_cvref_t<Err>, unexpected> && !std::is_same_v<std::remove_cvref_t<Err>, std::in_place_t> &&
                 std::is_constructible_v<E, Err>)
    constexpr explicit unexpected(Err&& e) : err_(std::forward<Err>(e)) {}

    /**
     * @brief Construct the error in place.
     * @param args The error's constructor arguments.
     */
    template <class... Args>
        requires std::is_constructible_v<E, Args...>
    constexpr explicit unexpected(std::in_place_t /*tag*/, Args&&... args) : err_(std::forward<Args>(args)...) {}

    /**
     * @brief Construct the error in place from an initializer list.
     * @param il   The list.
     * @param args Further constructor arguments.
     */
    template <class U, class... Args>
        requires std::is_constructible_v<E, std::initializer_list<U>&, Args...>
    constexpr explicit unexpected(std::in_place_t /*tag*/, std::initializer_list<U> il, Args&&... args) :
        err_(il, std::forward<Args>(args)...) {}

    /**
     * @brief The error.
     * @pre For an expected, `!has_value()`.
     * @return The error, with the value category of `*this`.
     */
    [[nodiscard]] constexpr const E& error() const& noexcept { return err_; }
    /**
     * @brief The error.
     * @pre For an expected, `!has_value()`.
     * @return The error, with the value category of `*this`.
     */
    [[nodiscard]] constexpr E& error() & noexcept { return err_; }
    /**
     * @brief The error.
     * @pre For an expected, `!has_value()`.
     * @return The error, with the value category of `*this`.
     */
    [[nodiscard]] constexpr const E&& error() const&& noexcept { return std::move(err_); }
    /**
     * @brief The error.
     * @pre For an expected, `!has_value()`.
     * @return The error, with the value category of `*this`.
     */
    [[nodiscard]] constexpr E&& error() && noexcept { return std::move(err_); }

    /**
     * @brief Whether two errors compare equal.
     * @param x One.
     * @param y The other.
     * @return `x.error() == y.error()`.
     */
    template <class E2>
    [[nodiscard]] friend constexpr bool operator==(const unexpected& x, const unexpected<E2>& y) {
        return x.error() == y.error();
    }

  private:
    E err_;
};

/** @brief Deduce `unexpected<E>` from the error, as `std::unexpected` does. */
template <class E>
unexpected(E) -> unexpected<E>;

// ------------------------------------------------------------- expected ----

/** @brief A T, or an E saying why there is none. */
template <class T, class E>
class expected {
    static_assert(!std::is_reference_v<T> && !std::is_function_v<T> && !std::is_array_v<T>,
                  "expected<T, E>: T must be an object type or void");
    static_assert(!std::is_same_v<std::remove_cv_t<T>, std::in_place_t> && !std::is_same_v<std::remove_cv_t<T>, unexpect_t> &&
                      !expected_detail::is_unexpected<std::remove_cv_t<T>>,
                  "expected<T, E>: T must not be in_place_t, unexpect_t or an unexpected");
    static_assert(expected_detail::valid_error<E>, "expected<T, E>: E must be a non-array, non-cv object type that is not an unexpected");

    template <class U, class G>
    friend class expected;

  public:
    /** @brief The value type, `T`. */
    using value_type = T;
    /** @brief The error type, `E`. */
    using error_type = E;
    /** @brief `unexpected<E>`, what holds an error on its own. */
    using unexpected_type = unexpected<E>;

    /** @brief The same error type over another value type `U`. */
    template <class U>
    using rebind = expected<U, error_type>;

    // ------------------------------------------------------ construction ----

    /** @brief Hold a value-initialised `T`. */
    constexpr expected()
        requires std::is_default_constructible_v<T>
        : val_(), has_(true) {}

    /**
     * @brief Copy `o`'s value or error.
     * @param o The source.
     */
    constexpr expected(const expected& o)
        requires(std::is_copy_constructible_v<T> && std::is_copy_constructible_v<E>)
        : has_(o.has_) {
        if (has_) {
            std::construct_at(std::addressof(val_), o.val_);
        } else {
            std::construct_at(std::addressof(err_), o.err_);
        }
    }

    /**
     * @brief Move `o`'s value or error.
     * @param o The source.
     */
    constexpr expected(expected&& o) noexcept(std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_constructible_v<E>)
        requires(std::is_move_constructible_v<T> && std::is_move_constructible_v<E>)
        : has_(o.has_) {
        if (has_) {
            std::construct_at(std::addressof(val_), std::move(o.val_));
        } else {
            std::construct_at(std::addressof(err_), std::move(o.err_));
        }
    }

    /**
     * @brief Convert from an expected of other, convertible types.
     * @param o The source.
     */
    template <class U, class G>
        requires(std::is_constructible_v<T, const U&> && std::is_constructible_v<E, const G&>)
    constexpr explicit(!std::is_convertible_v<const U&, T> || !std::is_convertible_v<const G&, E>) expected(const expected<U, G>& o) :
        has_(o.has_) {
        if (has_) {
            std::construct_at(std::addressof(val_), o.val_);
        } else {
            std::construct_at(std::addressof(err_), o.err_);
        }
    }

    /**
     * @brief Convert from an expected of other, convertible types, by move.
     * @param o The source.
     */
    template <class U, class G>
        requires(std::is_constructible_v<T, U> && std::is_constructible_v<E, G>)
    constexpr explicit(!std::is_convertible_v<U, T> || !std::is_convertible_v<G, E>) expected(expected<U, G>&& o) : has_(o.has_) {
        if (has_) {
            std::construct_at(std::addressof(val_), std::move(o.val_));
        } else {
            std::construct_at(std::addressof(err_), std::move(o.err_));
        }
    }

    /**
     * @brief Hold `v` as the value.
     * @param v The value.
     */
    template <class U = T>
        requires(!std::is_same_v<std::remove_cvref_t<U>, std::in_place_t> && !std::is_same_v<std::remove_cvref_t<U>, expected> &&
                 !std::is_same_v<std::remove_cvref_t<U>, unexpect_t> && !expected_detail::is_unexpected<std::remove_cvref_t<U>> &&
                 std::is_constructible_v<T, U>)
    constexpr explicit(!std::is_convertible_v<U, T>) expected(U&& v) : val_(std::forward<U>(v)), has_(true) {}

    /**
     * @brief Hold `e`'s error.
     * @param e The error.
     */
    template <class G>
        requires std::is_constructible_v<E, const G&>
    constexpr explicit(!std::is_convertible_v<const G&, E>) expected(const unexpected<G>& e) : err_(e.error()), has_(false) {}

    /**
     * @brief Hold `e`'s error, by move.
     * @param e The error.
     */
    template <class G>
        requires std::is_constructible_v<E, G>
    constexpr explicit(!std::is_convertible_v<G, E>) expected(unexpected<G>&& e) : err_(std::move(e).error()), has_(false) {}

    /**
     * @brief Construct the value in place.
     * @param args The value's constructor arguments.
     */
    template <class... Args>
        requires std::is_constructible_v<T, Args...>
    constexpr explicit expected(std::in_place_t /*tag*/, Args&&... args) : val_(std::forward<Args>(args)...), has_(true) {}

    /**
     * @brief Construct the error in place.
     * @param args The error's constructor arguments.
     */
    template <class... Args>
        requires std::is_constructible_v<E, Args...>
    constexpr explicit expected(unexpect_t /*tag*/, Args&&... args) : err_(std::forward<Args>(args)...), has_(false) {}

    /** @brief Destroy whichever alternative is held. */
    constexpr ~expected() { destroy(); }

    // -------------------------------------------------------- assignment ----

    /**
     * @brief Copy-assign, switching alternative as needed.
     * @param o The source.
     * @return `*this`.
     */
    constexpr expected& operator=(const expected& o)
        requires(std::is_copy_constructible_v<T> && std::is_copy_assignable_v<T> && std::is_copy_constructible_v<E> &&
                 std::is_copy_assignable_v<E>)
    {
        if (has_ && o.has_) {
            val_ = o.val_;
        } else if (!has_ && !o.has_) {
            err_ = o.err_;
        } else if (o.has_) {
            reinit_value(o.val_);
        } else {
            reinit_error(o.err_);
        }
        return *this;
    }

    /**
     * @brief Move-assign, switching alternative as needed.
     * @param o The source.
     * @return `*this`.
     */
    constexpr expected& operator=(expected&& o) noexcept(std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T> &&
                                                         std::is_nothrow_move_constructible_v<E> && std::is_nothrow_move_assignable_v<E>)
        requires(std::is_move_constructible_v<T> && std::is_move_assignable_v<T> && std::is_move_constructible_v<E> &&
                 std::is_move_assignable_v<E>)
    {
        if (has_ && o.has_) {
            val_ = std::move(o.val_);
        } else if (!has_ && !o.has_) {
            err_ = std::move(o.err_);
        } else if (o.has_) {
            reinit_value(std::move(o.val_));
        } else {
            reinit_error(std::move(o.err_));
        }
        return *this;
    }

    /**
     * @brief Assign a value.
     * @param v The value.
     * @return `*this`.
     */
    template <class U = T>
        requires(!std::is_same_v<std::remove_cvref_t<U>, expected> && !expected_detail::is_unexpected<std::remove_cvref_t<U>> &&
                 std::is_constructible_v<T, U> && std::is_assignable_v<T&, U>)
    constexpr expected& operator=(U&& v) {
        if (has_) {
            val_ = std::forward<U>(v);
        } else {
            reinit_value(std::forward<U>(v));
        }
        return *this;
    }

    /**
     * @brief Assign an error.
     * @param e The error.
     * @return `*this`.
     */
    template <class G>
        requires(std::is_constructible_v<E, const G&> && std::is_assignable_v<E&, const G&>)
    constexpr expected& operator=(const unexpected<G>& e) {
        if (has_) {
            reinit_error(e.error());
        } else {
            err_ = e.error();
        }
        return *this;
    }

    /**
     * @brief Assign an error, by move.
     * @param e The error.
     * @return `*this`.
     */
    template <class G>
        requires(std::is_constructible_v<E, G> && std::is_assignable_v<E&, G>)
    constexpr expected& operator=(unexpected<G>&& e) {
        if (has_) {
            reinit_error(std::move(e).error());
        } else {
            err_ = std::move(e).error();
        }
        return *this;
    }

    // --------------------------------------------------------- observers ----

    /**
     * @brief Whether a value (or success) is held.
     * @return `true` for a value, `false` for an error.
     */
    [[nodiscard]] constexpr bool has_value() const noexcept { return has_; }
    /**
     * @brief The same as has_value(), so `if (r)` tests for success.
     * @return Whether a value is held.
     */
    constexpr explicit operator bool() const noexcept { return has_; }

    /**
     * @brief Access the value's members.
     * @pre `has_value()`; an assertion checks it in debug builds.
     * @return A pointer to the value.
     */
    [[nodiscard]] constexpr const T* operator->() const noexcept {
        assert(has_);
        return std::addressof(val_);
    }
    /**
     * @brief Access the value's members.
     * @pre `has_value()`; an assertion checks it in debug builds.
     * @return A pointer to the value.
     */
    [[nodiscard]] constexpr T* operator->() noexcept {
        assert(has_);
        return std::addressof(val_);
    }
    /**
     * @brief The value, unchecked.
     * @pre `has_value()`; an assertion checks it in debug builds.
     * @return The value, with the value category of `*this`.
     */
    [[nodiscard]] constexpr const T& operator*() const& noexcept {
        assert(has_);
        return val_;
    }
    /**
     * @brief The value, unchecked.
     * @pre `has_value()`; an assertion checks it in debug builds.
     * @return The value, with the value category of `*this`.
     */
    [[nodiscard]] constexpr T& operator*() & noexcept {
        assert(has_);
        return val_;
    }
    /**
     * @brief The value, unchecked.
     * @pre `has_value()`; an assertion checks it in debug builds.
     * @return The value, with the value category of `*this`.
     */
    [[nodiscard]] constexpr const T&& operator*() const&& noexcept {
        assert(has_);
        return std::move(val_);
    }
    /**
     * @brief The value, unchecked.
     * @pre `has_value()`; an assertion checks it in debug builds.
     * @return The value, with the value category of `*this`.
     */
    [[nodiscard]] constexpr T&& operator*() && noexcept {
        assert(has_);
        return std::move(val_);
    }

    /**
     * @brief The value; on an error the process stops: there is no exception to throw.
     * @return The value, with the value category of `*this`.
     */
    [[nodiscard]] constexpr const T& value() const& {
        if (!has_) { expected_detail::bad_access("value() on an error"); }
        return val_;
    }
    /**
     * @brief The value; on an error the process stops: there is no exception to throw.
     * @return The value, with the value category of `*this`.
     */
    [[nodiscard]] constexpr T& value() & {
        if (!has_) { expected_detail::bad_access("value() on an error"); }
        return val_;
    }
    /**
     * @brief The value; on an error the process stops: there is no exception to throw.
     * @return The value, with the value category of `*this`.
     */
    [[nodiscard]] constexpr const T&& value() const&& {
        if (!has_) { expected_detail::bad_access("value() on an error"); }
        return std::move(val_);
    }
    /**
     * @brief The value; on an error the process stops: there is no exception to throw.
     * @return The value, with the value category of `*this`.
     */
    [[nodiscard]] constexpr T&& value() && {
        if (!has_) { expected_detail::bad_access("value() on an error"); }
        return std::move(val_);
    }

    /**
     * @brief The error.
     * @pre For an expected, `!has_value()`.
     * @return The error, with the value category of `*this`.
     */
    [[nodiscard]] constexpr const E& error() const& noexcept {
        assert(!has_);
        return err_;
    }
    /**
     * @brief The error.
     * @pre For an expected, `!has_value()`.
     * @return The error, with the value category of `*this`.
     */
    [[nodiscard]] constexpr E& error() & noexcept {
        assert(!has_);
        return err_;
    }
    /**
     * @brief The error.
     * @pre For an expected, `!has_value()`.
     * @return The error, with the value category of `*this`.
     */
    [[nodiscard]] constexpr const E&& error() const&& noexcept {
        assert(!has_);
        return std::move(err_);
    }
    /**
     * @brief The error.
     * @pre For an expected, `!has_value()`.
     * @return The error, with the value category of `*this`.
     */
    [[nodiscard]] constexpr E&& error() && noexcept {
        assert(!has_);
        return std::move(err_);
    }

    /**
     * @brief The value, or `v` converted to `T` on an error.
     * @param v The fallback.
     * @return The value or the fallback.
     */
    template <class U>
    [[nodiscard]] constexpr T value_or(U&& v) const& {
        static_assert(std::is_copy_constructible_v<T> && std::is_convertible_v<U, T>);
        return has_ ? val_ : static_cast<T>(std::forward<U>(v));
    }
    /**
     * @brief The value, or `v` converted to `T` on an error.
     * @param v The fallback.
     * @return The value or the fallback.
     */
    template <class U>
    [[nodiscard]] constexpr T value_or(U&& v) && {
        static_assert(std::is_move_constructible_v<T> && std::is_convertible_v<U, T>);
        return has_ ? std::move(val_) : static_cast<T>(std::forward<U>(v));
    }

    // ----------------------------------------------- monadic operations ----

    /**
     * @brief Chain a call that can fail: `f` on a value, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`); returns an expected with the same error type.
     * @return `f`'s result, or the error.
     */
    template <class F>
    constexpr auto and_then(F&& f) & {
        return and_then_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Chain a call that can fail: `f` on a value, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`); returns an expected with the same error type.
     * @return `f`'s result, or the error.
     */
    template <class F>
    constexpr auto and_then(F&& f) const& {
        return and_then_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Chain a call that can fail: `f` on a value, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`); returns an expected with the same error type.
     * @return `f`'s result, or the error.
     */
    template <class F>
    constexpr auto and_then(F&& f) && {
        return and_then_impl(std::move(*this), std::forward<F>(f));
    }
    /**
     * @brief Chain a call that can fail: `f` on a value, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`); returns an expected with the same error type.
     * @return `f`'s result, or the error.
     */
    template <class F>
    constexpr auto and_then(F&& f) const&& {
        return and_then_impl(std::move(*this), std::forward<F>(f));
    }

    /**
     * @brief Recover from an error: `f(error)` on an error, else the value unchanged.
     * @param f Called with the error; returns an expected with the same value type.
     * @return The value, or `f`'s result.
     */
    template <class F>
    constexpr auto or_else(F&& f) & {
        return or_else_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Recover from an error: `f(error)` on an error, else the value unchanged.
     * @param f Called with the error; returns an expected with the same value type.
     * @return The value, or `f`'s result.
     */
    template <class F>
    [[nodiscard]] constexpr auto or_else(F&& f) const& {
        return or_else_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Recover from an error: `f(error)` on an error, else the value unchanged.
     * @param f Called with the error; returns an expected with the same value type.
     * @return The value, or `f`'s result.
     */
    template <class F>
    constexpr auto or_else(F&& f) && {
        return or_else_impl(std::move(*this), std::forward<F>(f));
    }
    /**
     * @brief Recover from an error: `f(error)` on an error, else the value unchanged.
     * @param f Called with the error; returns an expected with the same value type.
     * @return The value, or `f`'s result.
     */
    template <class F>
    [[nodiscard]] constexpr auto or_else(F&& f) const&& {
        return or_else_impl(std::move(*this), std::forward<F>(f));
    }

    /**
     * @brief Map the value: an expected holding `f`'s result, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`).
     * @return `expected<U, E>`, `U` being `f`'s result type.
     */
    template <class F>
    constexpr auto transform(F&& f) & {
        return transform_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Map the value: an expected holding `f`'s result, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`).
     * @return `expected<U, E>`, `U` being `f`'s result type.
     */
    template <class F>
    constexpr auto transform(F&& f) const& {
        return transform_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Map the value: an expected holding `f`'s result, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`).
     * @return `expected<U, E>`, `U` being `f`'s result type.
     */
    template <class F>
    constexpr auto transform(F&& f) && {
        return transform_impl(std::move(*this), std::forward<F>(f));
    }
    /**
     * @brief Map the value: an expected holding `f`'s result, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`).
     * @return `expected<U, E>`, `U` being `f`'s result type.
     */
    template <class F>
    constexpr auto transform(F&& f) const&& {
        return transform_impl(std::move(*this), std::forward<F>(f));
    }

    /**
     * @brief Map the error: the value unchanged, else an expected holding `f(error)`.
     * @param f Called with the error.
     * @return `expected<T, G>`, `G` being `f`'s result type.
     */
    template <class F>
    constexpr auto transform_error(F&& f) & {
        return transform_error_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Map the error: the value unchanged, else an expected holding `f(error)`.
     * @param f Called with the error.
     * @return `expected<T, G>`, `G` being `f`'s result type.
     */
    template <class F>
    [[nodiscard]] constexpr auto transform_error(F&& f) const& {
        return transform_error_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Map the error: the value unchanged, else an expected holding `f(error)`.
     * @param f Called with the error.
     * @return `expected<T, G>`, `G` being `f`'s result type.
     */
    template <class F>
    constexpr auto transform_error(F&& f) && {
        return transform_error_impl(std::move(*this), std::forward<F>(f));
    }
    /**
     * @brief Map the error: the value unchanged, else an expected holding `f(error)`.
     * @param f Called with the error.
     * @return `expected<T, G>`, `G` being `f`'s result type.
     */
    template <class F>
    [[nodiscard]] constexpr auto transform_error(F&& f) const&& {
        return transform_error_impl(std::move(*this), std::forward<F>(f));
    }

    // -------------------------------------------------------- comparison ----

    /**
     * @brief Equal when both hold equal values (or both succeed) or both hold equal errors.
     * @param x One.
     * @param y The other.
     * @return Whether they are equal.
     */
    template <class T2, class E2>
        requires(!std::is_void_v<T2>)
    [[nodiscard]] friend constexpr bool operator==(const expected& x, const expected<T2, E2>& y) {
        if (x.has_value() != y.has_value()) { return false; }
        return x.has_value() ? static_cast<bool>(*x == *y) : static_cast<bool>(x.error() == y.error());
    }
    /**
     * @brief Equal when `x` holds a value equal to `v`.
     * @param x The expected.
     * @param v The value.
     * @return Whether they are equal.
     */
    template <class T2>
        requires(!expected_detail::is_expected<T2> && !expected_detail::is_unexpected<T2>)
    [[nodiscard]] friend constexpr bool operator==(const expected& x, const T2& v) {
        return x.has_value() && static_cast<bool>(*x == v);
    }
    /**
     * @brief Equal when `x` holds an error equal to `e.error()`.
     * @param x The expected.
     * @param e The error.
     * @return Whether they are equal.
     */
    template <class E2>
    [[nodiscard]] friend constexpr bool operator==(const expected& x, const unexpected<E2>& e) {
        return !x.has_value() && static_cast<bool>(x.error() == e.error());
    }

  private:
    /** @brief Destroy the held alternative, leaving raw storage. */
    constexpr void destroy() noexcept {
        if (has_) {
            std::destroy_at(std::addressof(val_));
        } else {
            std::destroy_at(std::addressof(err_));
        }
    }
    /**
     * @brief Replace the held alternative with a value built from `args`.
     * @param args The value's constructor arguments.
     */
    template <class... Args>
    constexpr void reinit_value(Args&&... args) {
        destroy();
        std::construct_at(std::addressof(val_), std::forward<Args>(args)...);
        has_ = true;
    }
    /**
     * @brief Replace the held alternative with an error built from `args`.
     * @param args The error's constructor arguments.
     */
    template <class... Args>
    constexpr void reinit_error(Args&&... args) {
        destroy();
        std::construct_at(std::addressof(err_), std::forward<Args>(args)...);
        has_ = false;
    }

    /**
     * @brief The one body of the four ref-qualified overloads above.
     * @param self `*this`, with the value category of the calling overload.
     * @param f    The callable.
     * @return The overloads' result.
     */
    template <class Self, class F>
    static constexpr auto and_then_impl(Self&& self, F&& f) {
        using U = std::remove_cvref_t<std::invoke_result_t<F, decltype(*std::forward<Self>(self))>>;
        static_assert(expected_detail::is_expected<U>, "and_then: F must return an expected");
        static_assert(std::is_same_v<typename U::error_type, E>, "and_then: F must return an expected with the same error type");
        if (self.has_value()) { return std::invoke(std::forward<F>(f), *std::forward<Self>(self)); }
        return U(unexpect, std::forward<Self>(self).error());
    }
    /**
     * @brief The one body of the four ref-qualified overloads above.
     * @param self `*this`, with the value category of the calling overload.
     * @param f    The callable.
     * @return The overloads' result.
     */
    template <class Self, class F>
    static constexpr auto or_else_impl(Self&& self, F&& f) {
        using G = std::remove_cvref_t<std::invoke_result_t<F, decltype(std::forward<Self>(self).error())>>;
        static_assert(expected_detail::is_expected<G>, "or_else: F must return an expected");
        static_assert(std::is_same_v<typename G::value_type, T>, "or_else: F must return an expected with the same value type");
        if (self.has_value()) { return G(std::in_place, *std::forward<Self>(self)); }
        return std::invoke(std::forward<F>(f), std::forward<Self>(self).error());
    }
    /**
     * @brief The one body of the four ref-qualified overloads above.
     * @param self `*this`, with the value category of the calling overload.
     * @param f    The callable.
     * @return The overloads' result.
     */
    template <class Self, class F>
    static constexpr auto transform_impl(Self&& self, F&& f) {
        using U = std::remove_cv_t<std::invoke_result_t<F, decltype(*std::forward<Self>(self))>>;
        using R = expected<U, E>;
        if (!self.has_value()) { return R(unexpect, std::forward<Self>(self).error()); }
        if constexpr (std::is_void_v<U>) {
            std::invoke(std::forward<F>(f), *std::forward<Self>(self));
            return R();
        } else {
            return R(std::in_place, std::invoke(std::forward<F>(f), *std::forward<Self>(self)));
        }
    }
    /**
     * @brief The one body of the four ref-qualified overloads above.
     * @param self `*this`, with the value category of the calling overload.
     * @param f    The callable.
     * @return The overloads' result.
     */
    template <class Self, class F>
    static constexpr auto transform_error_impl(Self&& self, F&& f) {
        using G = std::remove_cv_t<std::invoke_result_t<F, decltype(std::forward<Self>(self).error())>>;
        using R = expected<T, G>;
        if (self.has_value()) { return R(std::in_place, *std::forward<Self>(self)); }
        return R(unexpect, std::invoke(std::forward<F>(f), std::forward<Self>(self).error()));
    }

    union {
        T val_;
        E err_;
    };
    bool has_;
};

// ------------------------------------------------------ expected<void> ----

/** @brief Success with no value, or an E saying why not. */
template <class T, class E>
    requires std::is_void_v<T>
class expected<T, E> {
    static_assert(expected_detail::valid_error<E>,
                  "expected<void, E>: E must be a non-array, non-cv object type that is not an unexpected");

    template <class U, class G>
    friend class expected;

  public:
    /** @brief The value type, `T`. */
    using value_type = T;
    /** @brief The error type, `E`. */
    using error_type = E;
    /** @brief `unexpected<E>`, what holds an error on its own. */
    using unexpected_type = unexpected<E>;

    /** @brief The same error type over another value type `U`. */
    template <class U>
    using rebind = expected<U, error_type>;

    /** @brief Hold success. */
    constexpr expected() noexcept : has_(true) {}

    /**
     * @brief Copy `o`'s value or error.
     * @param o The source.
     */
    constexpr expected(const expected& o)
        requires std::is_copy_constructible_v<E>
        : has_(o.has_) {
        if (!has_) { std::construct_at(std::addressof(err_), o.err_); }
    }

    /**
     * @brief Move `o`'s value or error.
     * @param o The source.
     */
    constexpr expected(expected&& o) noexcept(std::is_nothrow_move_constructible_v<E>)
        requires std::is_move_constructible_v<E>
        : has_(o.has_) {
        if (!has_) { std::construct_at(std::addressof(err_), std::move(o.err_)); }
    }

    /**
     * @brief Convert from an expected of other, convertible types.
     * @param o The source.
     */
    template <class U, class G>
        requires(std::is_void_v<U> && std::is_constructible_v<E, const G&>)
    constexpr explicit(!std::is_convertible_v<const G&, E>) expected(const expected<U, G>& o) : has_(o.has_) {
        if (!has_) { std::construct_at(std::addressof(err_), o.err_); }
    }

    /**
     * @brief Convert from an expected of other, convertible types, by move.
     * @param o The source.
     */
    template <class U, class G>
        requires(std::is_void_v<U> && std::is_constructible_v<E, G>)
    constexpr explicit(!std::is_convertible_v<G, E>) expected(expected<U, G>&& o) : has_(o.has_) {
        if (!has_) { std::construct_at(std::addressof(err_), std::move(o.err_)); }
    }

    /**
     * @brief Hold `e`'s error.
     * @param e The error.
     */
    template <class G>
        requires std::is_constructible_v<E, const G&>
    constexpr explicit(!std::is_convertible_v<const G&, E>) expected(const unexpected<G>& e) : err_(e.error()), has_(false) {}

    /**
     * @brief Hold `e`'s error, by move.
     * @param e The error.
     */
    template <class G>
        requires std::is_constructible_v<E, G>
    constexpr explicit(!std::is_convertible_v<G, E>) expected(unexpected<G>&& e) : err_(std::move(e).error()), has_(false) {}

    /** @brief Hold success. */
    constexpr explicit expected(std::in_place_t /*tag*/) noexcept : has_(true) {}

    /**
     * @brief Construct the error in place.
     * @param args The error's constructor arguments.
     */
    template <class... Args>
        requires std::is_constructible_v<E, Args...>
    constexpr explicit expected(unexpect_t /*tag*/, Args&&... args) : err_(std::forward<Args>(args)...), has_(false) {}

    /** @brief Destroy whichever alternative is held. */
    constexpr ~expected() {
        if (!has_) { std::destroy_at(std::addressof(err_)); }
    }

    /**
     * @brief Copy-assign, switching alternative as needed.
     * @param o The source.
     * @return `*this`.
     */
    constexpr expected& operator=(const expected& o)
        requires(std::is_copy_constructible_v<E> && std::is_copy_assignable_v<E>)
    {
        if (has_ && !o.has_) {
            std::construct_at(std::addressof(err_), o.err_);
            has_ = false;
        } else if (!has_ && o.has_) {
            emplace();
        } else if (!has_) {
            err_ = o.err_;
        }
        return *this;
    }

    /**
     * @brief Move-assign, switching alternative as needed.
     * @param o The source.
     * @return `*this`.
     */
    constexpr expected& operator=(expected&& o) noexcept(std::is_nothrow_move_constructible_v<E> && std::is_nothrow_move_assignable_v<E>)
        requires(std::is_move_constructible_v<E> && std::is_move_assignable_v<E>)
    {
        if (has_ && !o.has_) {
            std::construct_at(std::addressof(err_), std::move(o.err_));
            has_ = false;
        } else if (!has_ && o.has_) {
            emplace();
        } else if (!has_) {
            err_ = std::move(o.err_);
        }
        return *this;
    }

    /**
     * @brief Assign an error.
     * @param e The error.
     * @return `*this`.
     */
    template <class G>
        requires(std::is_constructible_v<E, const G&> && std::is_assignable_v<E&, const G&>)
    constexpr expected& operator=(const unexpected<G>& e) {
        if (has_) {
            std::construct_at(std::addressof(err_), e.error());
            has_ = false;
        } else {
            err_ = e.error();
        }
        return *this;
    }

    /**
     * @brief Assign an error, by move.
     * @param e The error.
     * @return `*this`.
     */
    template <class G>
        requires(std::is_constructible_v<E, G> && std::is_assignable_v<E&, G>)
    constexpr expected& operator=(unexpected<G>&& e) {
        if (has_) {
            std::construct_at(std::addressof(err_), std::move(e).error());
            has_ = false;
        } else {
            err_ = std::move(e).error();
        }
        return *this;
    }

    /** @brief Make this hold success. */
    constexpr void emplace() noexcept {
        if (!has_) {
            std::destroy_at(std::addressof(err_));
            has_ = true;
        }
    }

    /**
     * @brief Whether a value (or success) is held.
     * @return `true` for a value, `false` for an error.
     */
    [[nodiscard]] constexpr bool has_value() const noexcept { return has_; }
    /**
     * @brief The same as has_value(), so `if (r)` tests for success.
     * @return Whether a value is held.
     */
    constexpr explicit operator bool() const noexcept { return has_; }

    /**
     * @brief Nothing: `expected<void, E>` holds no value.
     * @pre `has_value()`; an assertion checks it in debug builds.
     */
    constexpr void operator*() const noexcept { assert(has_); }

    /** @brief Nothing; on an error the process stops: there is no exception to throw. */
    constexpr void value() const& {
        if (!has_) { expected_detail::bad_access("value() on an error"); }
    }
    /** @brief Nothing; on an error the process stops: there is no exception to throw. */
    constexpr void value() && {
        if (!has_) { expected_detail::bad_access("value() on an error"); }
    }

    /**
     * @brief The error.
     * @pre For an expected, `!has_value()`.
     * @return The error, with the value category of `*this`.
     */
    [[nodiscard]] constexpr const E& error() const& noexcept {
        assert(!has_);
        return err_;
    }
    /**
     * @brief The error.
     * @pre For an expected, `!has_value()`.
     * @return The error, with the value category of `*this`.
     */
    [[nodiscard]] constexpr E& error() & noexcept {
        assert(!has_);
        return err_;
    }
    /**
     * @brief The error.
     * @pre For an expected, `!has_value()`.
     * @return The error, with the value category of `*this`.
     */
    [[nodiscard]] constexpr const E&& error() const&& noexcept {
        assert(!has_);
        return std::move(err_);
    }
    /**
     * @brief The error.
     * @pre For an expected, `!has_value()`.
     * @return The error, with the value category of `*this`.
     */
    [[nodiscard]] constexpr E&& error() && noexcept {
        assert(!has_);
        return std::move(err_);
    }

    /**
     * @brief Chain a call that can fail: `f` on a value, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`); returns an expected with the same error type.
     * @return `f`'s result, or the error.
     */
    template <class F>
    constexpr auto and_then(F&& f) & {
        return and_then_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Chain a call that can fail: `f` on a value, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`); returns an expected with the same error type.
     * @return `f`'s result, or the error.
     */
    template <class F>
    constexpr auto and_then(F&& f) const& {
        return and_then_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Chain a call that can fail: `f` on a value, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`); returns an expected with the same error type.
     * @return `f`'s result, or the error.
     */
    template <class F>
    constexpr auto and_then(F&& f) && {
        return and_then_impl(std::move(*this), std::forward<F>(f));
    }
    /**
     * @brief Chain a call that can fail: `f` on a value, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`); returns an expected with the same error type.
     * @return `f`'s result, or the error.
     */
    template <class F>
    constexpr auto and_then(F&& f) const&& {
        return and_then_impl(std::move(*this), std::forward<F>(f));
    }

    /**
     * @brief Recover from an error: `f(error)` on an error, else the value unchanged.
     * @param f Called with the error; returns an expected with the same value type.
     * @return The value, or `f`'s result.
     */
    template <class F>
    constexpr auto or_else(F&& f) & {
        return or_else_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Recover from an error: `f(error)` on an error, else the value unchanged.
     * @param f Called with the error; returns an expected with the same value type.
     * @return The value, or `f`'s result.
     */
    template <class F>
    constexpr auto or_else(F&& f) const& {
        return or_else_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Recover from an error: `f(error)` on an error, else the value unchanged.
     * @param f Called with the error; returns an expected with the same value type.
     * @return The value, or `f`'s result.
     */
    template <class F>
    constexpr auto or_else(F&& f) && {
        return or_else_impl(std::move(*this), std::forward<F>(f));
    }
    /**
     * @brief Recover from an error: `f(error)` on an error, else the value unchanged.
     * @param f Called with the error; returns an expected with the same value type.
     * @return The value, or `f`'s result.
     */
    template <class F>
    constexpr auto or_else(F&& f) const&& {
        return or_else_impl(std::move(*this), std::forward<F>(f));
    }

    /**
     * @brief Map the value: an expected holding `f`'s result, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`).
     * @return `expected<U, E>`, `U` being `f`'s result type.
     */
    template <class F>
    constexpr auto transform(F&& f) & {
        return transform_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Map the value: an expected holding `f`'s result, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`).
     * @return `expected<U, E>`, `U` being `f`'s result type.
     */
    template <class F>
    constexpr auto transform(F&& f) const& {
        return transform_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Map the value: an expected holding `f`'s result, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`).
     * @return `expected<U, E>`, `U` being `f`'s result type.
     */
    template <class F>
    constexpr auto transform(F&& f) && {
        return transform_impl(std::move(*this), std::forward<F>(f));
    }
    /**
     * @brief Map the value: an expected holding `f`'s result, else the error unchanged.
     * @param f Called with the value (nothing for `expected<void, E>`).
     * @return `expected<U, E>`, `U` being `f`'s result type.
     */
    template <class F>
    constexpr auto transform(F&& f) const&& {
        return transform_impl(std::move(*this), std::forward<F>(f));
    }

    /**
     * @brief Map the error: the value unchanged, else an expected holding `f(error)`.
     * @param f Called with the error.
     * @return `expected<T, G>`, `G` being `f`'s result type.
     */
    template <class F>
    constexpr auto transform_error(F&& f) & {
        return transform_error_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Map the error: the value unchanged, else an expected holding `f(error)`.
     * @param f Called with the error.
     * @return `expected<T, G>`, `G` being `f`'s result type.
     */
    template <class F>
    [[nodiscard]] constexpr auto transform_error(F&& f) const& {
        return transform_error_impl(*this, std::forward<F>(f));
    }
    /**
     * @brief Map the error: the value unchanged, else an expected holding `f(error)`.
     * @param f Called with the error.
     * @return `expected<T, G>`, `G` being `f`'s result type.
     */
    template <class F>
    constexpr auto transform_error(F&& f) && {
        return transform_error_impl(std::move(*this), std::forward<F>(f));
    }
    /**
     * @brief Map the error: the value unchanged, else an expected holding `f(error)`.
     * @param f Called with the error.
     * @return `expected<T, G>`, `G` being `f`'s result type.
     */
    template <class F>
    [[nodiscard]] constexpr auto transform_error(F&& f) const&& {
        return transform_error_impl(std::move(*this), std::forward<F>(f));
    }

    /**
     * @brief Equal when both hold equal values (or both succeed) or both hold equal errors.
     * @param x One.
     * @param y The other.
     * @return Whether they are equal.
     */
    template <class T2, class E2>
        requires std::is_void_v<T2>
    [[nodiscard]] friend constexpr bool operator==(const expected& x, const expected<T2, E2>& y) {
        if (x.has_value() != y.has_value()) { return false; }
        return x.has_value() || static_cast<bool>(x.error() == y.error());
    }
    /**
     * @brief Equal when `x` holds an error equal to `e.error()`.
     * @param x The expected.
     * @param e The error.
     * @return Whether they are equal.
     */
    template <class E2>
    [[nodiscard]] friend constexpr bool operator==(const expected& x, const unexpected<E2>& e) {
        return !x.has_value() && static_cast<bool>(x.error() == e.error());
    }

  private:
    /**
     * @brief The one body of the four ref-qualified overloads above.
     * @param self `*this`, with the value category of the calling overload.
     * @param f    The callable.
     * @return The overloads' result.
     */
    template <class Self, class F>
    static constexpr auto and_then_impl(Self&& self, F&& f) {
        using U = std::remove_cvref_t<std::invoke_result_t<F>>;
        static_assert(expected_detail::is_expected<U>, "and_then: F must return an expected");
        static_assert(std::is_same_v<typename U::error_type, E>, "and_then: F must return an expected with the same error type");
        if (self.has_value()) { return std::invoke(std::forward<F>(f)); }
        return U(unexpect, std::forward<Self>(self).error());
    }
    /**
     * @brief The one body of the four ref-qualified overloads above.
     * @param self `*this`, with the value category of the calling overload.
     * @param f    The callable.
     * @return The overloads' result.
     */
    template <class Self, class F>
    static constexpr auto or_else_impl(Self&& self, F&& f) {
        using G = std::remove_cvref_t<std::invoke_result_t<F, decltype(std::forward<Self>(self).error())>>;
        static_assert(expected_detail::is_expected<G>, "or_else: F must return an expected");
        static_assert(std::is_same_v<typename G::value_type, T>, "or_else: F must return an expected with the same value type");
        if (self.has_value()) { return G(); }
        return std::invoke(std::forward<F>(f), std::forward<Self>(self).error());
    }
    /**
     * @brief The one body of the four ref-qualified overloads above.
     * @param self `*this`, with the value category of the calling overload.
     * @param f    The callable.
     * @return The overloads' result.
     */
    template <class Self, class F>
    static constexpr auto transform_impl(Self&& self, F&& f) {
        using U = std::remove_cv_t<std::invoke_result_t<F>>;
        using R = expected<U, E>;
        if (!self.has_value()) { return R(unexpect, std::forward<Self>(self).error()); }
        if constexpr (std::is_void_v<U>) {
            std::invoke(std::forward<F>(f));
            return R();
        } else {
            return R(std::in_place, std::invoke(std::forward<F>(f)));
        }
    }
    /**
     * @brief The one body of the four ref-qualified overloads above.
     * @param self `*this`, with the value category of the calling overload.
     * @param f    The callable.
     * @return The overloads' result.
     */
    template <class Self, class F>
    static constexpr auto transform_error_impl(Self&& self, F&& f) {
        using G = std::remove_cv_t<std::invoke_result_t<F, decltype(std::forward<Self>(self).error())>>;
        using R = expected<T, G>;
        if (self.has_value()) { return R(); }
        return R(unexpect, std::invoke(std::forward<F>(f), std::forward<Self>(self).error()));
    }

    union {
        E err_;
    };
    bool has_;
};

} // namespace blasius::inline own_expected

#endif // BLASIUS_HAS_STD_EXPECTED

#endif // BLASIUS_EXPECTED_HPP
