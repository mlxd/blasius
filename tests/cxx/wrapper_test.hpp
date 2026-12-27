// SPDX-License-Identifier: Apache-2.0
/**
 * @file wrapper_test.hpp
 * @brief Shared by the C++ wrapper tests: checks that work under -fno-exceptions, a clean
 *        environment, and small string helpers.
 *
 * The tests include only the public blasius.hpp (and, for the attribution case,
 * the private C entry point the Python module uses), so they see exactly what a
 * Consumer sees.
 */
#ifndef BLASIUS_WRAPPER_TEST_HPP
#define BLASIUS_WRAPPER_TEST_HPP

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unistd.h>

#include "blasius/blasius.hpp"

#ifndef __GLIBC__ // whose <unistd.h> declares it
extern "C" char** environ;
#endif

/** @brief Fail the test (print the location and exit 1) unless @p cond holds; works under -fno-exceptions. */
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                                 \
        }                                                                                 \
    } while (0)

/** @brief `expr` (an expected) holds a value; for a status-only call, the value `status::ok`. */
#define CHECK_OK(expr)                                                                                                         \
    do {                                                                                                                       \
        const auto& r_ = (expr);                                                                                               \
        if (!r_.has_value()) {                                                                                                 \
            std::fprintf(stderr, "%s:%d: %s failed: %s\n", __FILE__, __LINE__, #expr, wrapper_test::name(r_.error()).c_str()); \
            std::exit(1);                                                                                                      \
        }                                                                                                                      \
        if (!wrapper_test::is_plain_ok(r_, #expr, __FILE__, __LINE__)) { std::exit(1); }                                       \
    } while (0)

/** @brief `expr` (a status-only call) succeeded with the non-failure status `want`. */
#define CHECK_SUCCESS(expr, want)                                                                                           \
    do {                                                                                                                    \
        const auto& r_ = (expr);                                                                                            \
        if (!r_.has_value() || *r_ != (want)) {                                                                             \
            std::fprintf(stderr, "%s:%d: %s returned %s%s, expected the value %s\n", __FILE__, __LINE__, #expr,             \
                         r_.has_value() ? "" : "the error ", wrapper_test::name(r_.has_value() ? *r_ : r_.error()).c_str(), \
                         wrapper_test::name(want).c_str());                                                                 \
            std::exit(1);                                                                                                   \
        }                                                                                                                   \
    } while (0)

/** @brief `expr` (an expected) holds the error `want`. */
#define CHECK_ERR(expr, want)                                                                                                        \
    do {                                                                                                                             \
        const auto& r_ = (expr);                                                                                                     \
        if (r_.has_value()) {                                                                                                        \
            std::fprintf(stderr, "%s:%d: %s succeeded, expected %s\n", __FILE__, __LINE__, #expr, wrapper_test::name(want).c_str()); \
            std::exit(1);                                                                                                            \
        }                                                                                                                            \
        if (r_.error() != (want)) {                                                                                                  \
            std::fprintf(stderr, "%s:%d: %s returned %s, expected %s\n", __FILE__, __LINE__, #expr,                                  \
                         wrapper_test::name(r_.error()).c_str(), wrapper_test::name(want).c_str());                                  \
            std::exit(1);                                                                                                            \
        }                                                                                                                            \
    } while (0)

namespace wrapper_test {

/** @brief A status's name, for messages. */
inline std::string name(blasius::status s) { return std::string(blasius::status_string(s)); }
/** @brief A sparse status's name, for messages. */
inline std::string name(blasius::sparse_status s) { return std::string(blasius::sparse_status_string(s)); }

/**
 * @brief A status-only result's value is `ok` (not `shadowed` or another success); any other
 *        expected's value is just there.
 */
template <class R>
bool is_plain_ok(const R& r, const char* expr, const char* file, int line) {
    if constexpr (std::is_same_v<typename R::value_type, blasius::status>) {
        if (*r != blasius::status::ok) {
            std::fprintf(stderr, "%s:%d: %s succeeded with %s, expected ok\n", file, line, expr, name(*r).c_str());
            return false;
        }
    }
    return true;
}

/**
 * @brief Unset every BLASIUS_* variable and point BLASIUS_CONFIG at no file, so nothing outside the
 *        test configures BLASius.
 *
 * Call before any BLASius call.
 */
inline void clean_environment() {
    for (;;) {
        std::string found;
        for (char** e = environ; *e != nullptr; ++e) {
            if (std::strncmp(*e, "BLASIUS_", 8) != 0) { continue; }
            const char* eq = std::strchr(*e, '=');
            found.assign(*e, eq != nullptr ? static_cast<std::size_t>(eq - *e) : std::strlen(*e));
            break;
        }
        if (found.empty()) { break; }
        unsetenv(found.c_str());
    }
    setenv("BLASIUS_CONFIG", "", 1); // empty: no config file
}

/** @brief The last path component. */
inline std::string_view base(std::string_view path) {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

/** @brief An optional string equals `want` (std::nullopt: absent). */
inline bool eq(const std::optional<std::string>& got, std::optional<std::string_view> want) {
    if (!got.has_value() || !want.has_value()) { return got.has_value() == want.has_value(); }
    return *got == *want;
}

/** @brief Whether @p s is present and contains @p part. */
inline bool contains(const std::optional<std::string>& s, std::string_view part) {
    return s.has_value() && s->find(part) != std::string::npos;
}

/** @brief @p s for printing: its text, or "(null)". */
inline const char* show(const std::optional<std::string>& s) { return s.has_value() ? s->c_str() : "(null)"; }

} // namespace wrapper_test

#endif // BLASIUS_WRAPPER_TEST_HPP
