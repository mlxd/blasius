// SPDX-License-Identifier: Apache-2.0
/**
 * @file blasius_toml.hpp
 * @brief The blasius.toml subset: one reader and one line-preserving writer.
 *
 * The file is flat dotted keys, one per line:
 *
 *     # comment
 *     dense.provider = "mkl,threading=serial"   # trailing comment
 *     dense.lp64.auto_order = ["mkl", "openblas"]
 *     threads = 8
 *
 * Values are a basic or literal string, a decimal integer (64-bit) or
 * a single-line array of strings. Anything else that is valid TOML
 * (tables, quoted or space-separated keys, multi-line strings or
 * arrays, floats, booleans, dates, non-decimal integers, integers
 * beyond 64 bits) is reported as status::unsupported, never guessed
 * at: every file the reader accepts means the same to Python's
 * tomllib. Text that is not TOML is status::syntax_error.
 *
 * Nothing throws on invalid input and the code builds under
 * -fno-exceptions. Allocation failure terminates.
 */
#ifndef BLASIUS_CONFIG_BLASIUS_TOML_HPP
#define BLASIUS_CONFIG_BLASIUS_TOML_HPP

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace blasius::toml {

enum class status : std::uint8_t {
    ok,
    syntax_error,  /**< not valid TOML */
    unsupported,   /**< valid TOML outside the subset */
    duplicate_key, /**< a key twice, or a key that is also the parent of another */
    bad_argument,  /**< the writer was given a key or value it can not encode */
};

/** @brief Name of a status ("ok", "syntax_error", ...). */
[[nodiscard]] const char* to_string(status s) noexcept;

/** @brief Outcome plus where it went wrong. */
struct error {
    status code = status::ok;
    std::size_t line = 0;     /**< 1-based; 0 when not tied to a line */
    const char* message = ""; /**< static text */
    [[nodiscard]] explicit operator bool() const noexcept { return code == status::ok; }
};

/** @brief The value types blasius.toml allows. */
enum class kind : std::uint8_t { string, integer, string_array };

/** @brief One value: a string, an integer or an array of strings, as `type` says. */
struct value {
    blasius::toml::kind type = kind::string; /**< Which member holds the value. */
    std::string text;                        /**< kind::string */
    std::int64_t number = 0;                 /**< kind::integer */
    std::vector<std::string> items;          /**< kind::string_array */

    /** @brief A string value. */
    [[nodiscard]] static value from_string(std::string_view s) {
        return value{.type = kind::string, .text = std::string(s), .number = 0, .items = {}};
    }
    /** @brief An integer value. */
    [[nodiscard]] static value from_integer(std::int64_t n) { return value{.type = kind::integer, .text = {}, .number = n, .items = {}}; }
    /** @brief A string-array value. */
    [[nodiscard]] static value from_array(std::vector<std::string> v) {
        return value{.type = kind::string_array, .text = {}, .number = 0, .items = std::move(v)};
    }
    friend bool operator==(const value&, const value&) = default;
};

/**
 * @brief One `key = value` line.
 *
 * Offsets are byte offsets into the parsed text.
 */
struct entry {
    std::string key;             /**< dotted, e.g. "dense.lp64.provider" */
    value val{};                 /**< the value */
    std::size_t line = 0;        /**< 1-based */
    std::size_t value_begin = 0; /**< first byte of the value */
    std::size_t value_end = 0;   /**< one past the last byte of the value (before spaces and comment) */
};

/** @brief A parsed file: its `key = value` lines, in order. */
struct document {
    std::vector<entry> entries; /**< in file order */

    /**
     * @brief The entry for `key`.
     * @param key A dotted key.
     * @return The entry, or null when the file has none.
     */
    [[nodiscard]] const entry* find(std::string_view key) const noexcept {
        for (const auto& e : entries) {
            if (e.key == key) { return &e; }
        }
        return nullptr;
    }
};

/**
 * @brief Read `text`.
 *
 * On any status other than ok, `out` is empty.
 */
[[nodiscard]] error parse(std::string_view text, document& out) noexcept;

/**
 * @brief A line to set.
 *
 * The key is replaced if present, and appended if not.
 */
struct replacement {
    std::string key;
    value val{};
};

/**
 * @brief Set `replacements` in `text`, leaving every other byte alone.
 *
 *        For a key already in the file only the value text changes: the
 *        indentation, key spelling, spacing around `=` and any trailing
 *        comment stay. A key that is absent is appended as `key = value` on a
 *        new last line, using the file's line ending. `text` must itself be
 *        accepted by parse(), and the result is checked with parse() too (so
 *        a key that would clash with an existing one is refused). On failure
 *        `out` is empty.
 */
[[nodiscard]] error rewrite(std::string_view text, std::span<const replacement> replacements, std::string& out) noexcept;

} // namespace blasius::toml

#endif // BLASIUS_CONFIG_BLASIUS_TOML_HPP
