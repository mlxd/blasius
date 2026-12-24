// SPDX-License-Identifier: Apache-2.0
/**
 * @file blasius_toml.cpp
 * @brief The blasius.toml reader and line-preserving writer (blasius_toml.hpp).
 */
#include "blasius_toml.hpp"

#include <algorithm>
#include <cstdio>
#include <set>
#include <utility>

namespace blasius::toml {

const char* to_string(status s) noexcept {
    switch (s) {
        case status::ok: return "ok";
        case status::syntax_error: return "syntax_error";
        case status::unsupported: return "unsupported";
        case status::duplicate_key: return "duplicate_key";
        case status::bad_argument: return "bad_argument";
    }
    return "unknown";
}

namespace {

using sv = std::string_view;

error fail(status s, std::size_t line, const char* msg) { return error{.code = s, .line = line, .message = msg}; }

bool is_ws(char c) { return c == ' ' || c == '\t'; }

// Control characters other than tab, and DEL, are not allowed in strings or comments.
bool is_forbidden_control(unsigned char c) { return (c < 0x20 && c != '\t') || c == 0x7f; }

bool is_bare_key_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }

// Strict UTF-8 (RFC 3629): no overlong forms, no surrogates, nothing above U+10FFFF.
// Returns the offset of the first bad byte, or npos.
std::size_t first_invalid_utf8(sv s) {
    std::size_t i = 0;
    while (i < s.size()) {
        const auto b0 = static_cast<unsigned char>(s[i]);
        std::size_t n = 0;
        unsigned lo = 0x80;
        unsigned hi = 0xBF;
        if (b0 < 0x80) {
            ++i;
            continue;
        }
        if (b0 >= 0xC2 && b0 <= 0xDF) {
            n = 1;
        } else if (b0 >= 0xE0 && b0 <= 0xEF) {
            n = 2;
            if (b0 == 0xE0) { lo = 0xA0; }
            if (b0 == 0xED) { hi = 0x9F; }
        } else if (b0 >= 0xF0 && b0 <= 0xF4) {
            n = 3;
            if (b0 == 0xF0) { lo = 0x90; }
            if (b0 == 0xF4) { hi = 0x8F; }
        } else {
            return i;
        }
        for (std::size_t k = 1; k <= n; ++k) {
            if (i + k >= s.size()) { return i; }
            const auto b = static_cast<unsigned char>(s[i + k]);
            const unsigned l = (k == 1) ? lo : 0x80;
            const unsigned h = (k == 1) ? hi : 0xBF;
            if (b < l || b > h) { return i; }
        }
        i += n + 1;
    }
    return sv::npos;
}

/** @brief Append a Unicode code point as UTF-8. */
void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0U | (cp >> 6));
        out += static_cast<char>(0x80U | (cp & 0x3FU));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0U | (cp >> 12));
        out += static_cast<char>(0x80U | ((cp >> 6) & 0x3FU));
        out += static_cast<char>(0x80U | (cp & 0x3FU));
    } else {
        out += static_cast<char>(0xF0U | (cp >> 18));
        out += static_cast<char>(0x80U | ((cp >> 12) & 0x3FU));
        out += static_cast<char>(0x80U | ((cp >> 6) & 0x3FU));
        out += static_cast<char>(0x80U | (cp & 0x3FU));
    }
}

// ---------------------------------------------------------------- reader ----

// Cursor over one line (without its line ending).
/** @brief A position in the text, with the current line number. */
struct line_cursor {
    sv text; // the whole line
    std::size_t pos = 0;
    std::size_t base = 0; // offset of text[0] in the document
    std::size_t number = 0;

    [[nodiscard]] bool done() const { return pos >= text.size(); }
    [[nodiscard]] char peek(std::size_t k = 0) const { return pos + k < text.size() ? text[pos + k] : '\0'; }
    void skip_ws() {
        while (!done() && is_ws(text[pos])) {
            ++pos;
        }
    }
};

// A comment must hold no forbidden control characters.
/** @brief Accept only a comment or the end of the line after a value. */
error check_comment(const line_cursor& c) {
    for (std::size_t i = c.pos; i < c.text.size(); ++i) {
        if (is_forbidden_control(static_cast<unsigned char>(c.text[i]))) {
            return fail(status::syntax_error, c.number, "control character in comment");
        }
    }
    return {};
}

// Whatever may follow a value on its line: spaces, then an optional comment.
/** @brief Consume the rest of a line after a value. */
error finish_line(line_cursor& c) {
    c.skip_ws();
    if (c.done()) { return {}; }
    if (c.peek() == '#') { return check_comment(c); }
    return fail(status::syntax_error, c.number, "unexpected text after value");
}

/** @brief A hex digit's value, or -1. */
int hex_digit(char c) {
    if (c >= '0' && c <= '9') { return c - '0'; }
    if (c >= 'a' && c <= 'f') { return c - 'a' + 10; }
    if (c >= 'A' && c <= 'F') { return c - 'A' + 10; }
    return -1;
}

// c.pos is on the opening quote.
/** @brief Parse a quoted string, decoding its escapes. */
error parse_string(line_cursor& c, std::string& out) {
    const char quote = c.peek();
    if (c.peek(1) == quote && c.peek(2) == quote) { return fail(status::unsupported, c.number, "multi-line strings are not supported"); }
    ++c.pos;
    out.clear();
    for (;;) {
        if (c.done()) { return fail(status::syntax_error, c.number, "unterminated string"); }
        const char ch = c.text[c.pos];
        if (ch == quote) {
            ++c.pos;
            return {};
        }
        if (is_forbidden_control(static_cast<unsigned char>(ch))) {
            return fail(status::syntax_error, c.number, "control character in string");
        }
        if (quote == '\'' || ch != '\\') {
            out += ch;
            ++c.pos;
            continue;
        }
        // Escape in a basic string.
        ++c.pos;
        if (c.done()) { return fail(status::syntax_error, c.number, "unterminated string"); }
        const char e = c.text[c.pos++];
        switch (e) {
            case 'b': out += '\b'; break;
            case 't': out += '\t'; break;
            case 'n': out += '\n'; break;
            case 'f': out += '\f'; break;
            case 'r': out += '\r'; break;
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case 'u':
            case 'U': {
                const std::size_t digits = (e == 'u') ? 4 : 8;
                std::uint32_t cp = 0;
                for (std::size_t k = 0; k < digits; ++k) {
                    const int h = hex_digit(c.peek(k));
                    if (h < 0) { return fail(status::syntax_error, c.number, "bad unicode escape"); }
                    cp = (cp << 4) | static_cast<std::uint32_t>(h);
                }
                c.pos += digits;
                if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
                    return fail(status::syntax_error, c.number, "unicode escape is not a scalar value");
                }
                append_utf8(out, cp);
                break;
            }
            case 'e':
            case 'x': return fail(status::unsupported, c.number, "escape from a newer TOML version");
            default: return fail(status::syntax_error, c.number, "unknown escape");
        }
    }
}

/** @brief Parse a decimal integer, rejecting overflow and TOML forms the subset leaves out. */
error parse_integer(sv tok, std::size_t line, std::int64_t& out) {
    std::size_t i = 0;
    bool neg = false;
    if (i < tok.size() && (tok[i] == '+' || tok[i] == '-')) { neg = tok[i] == '-', ++i; }
    const sv digits = tok.substr(i);
    if (digits.empty() || digits.front() == '_' || digits.back() == '_') { return fail(status::syntax_error, line, "malformed integer"); }
    if (digits.size() > 1 && digits.front() == '0') { return fail(status::syntax_error, line, "leading zero"); }
    std::uint64_t acc = 0;
    const std::uint64_t limit = neg ? (std::uint64_t{1} << 63) : (std::uint64_t{1} << 63) - 1;
    bool overflow = false;
    bool prev_us = false;
    for (const char d : digits) {
        if (d == '_') {
            if (prev_us) { return fail(status::syntax_error, line, "malformed integer"); }
            prev_us = true;
            continue;
        }
        prev_us = false;
        if (d < '0' || d > '9') { return fail(status::syntax_error, line, "malformed integer"); }
        const auto dv = static_cast<std::uint64_t>(d - '0');
        if (acc > (limit - dv) / 10) {
            overflow = true;
        } else {
            acc = (acc * 10) + dv;
        }
    }
    if (overflow) { return fail(status::unsupported, line, "integer does not fit in 64 bits"); }
    out = neg ? static_cast<std::int64_t>(0 - acc) : static_cast<std::int64_t>(acc);
    return {};
}

// A bare token that is not a decimal integer: valid TOML of another type, or garbage?
/** @brief Say why a bare token is not a value the subset accepts. */
error classify_bare(sv tok, std::size_t line) {
    if (tok == "true" || tok == "false") { return fail(status::unsupported, line, "booleans are not supported"); }
    sv rest = tok;
    if (!rest.empty() && (rest.front() == '+' || rest.front() == '-')) { rest.remove_prefix(1); }
    if (rest == "inf" || rest == "nan") { return fail(status::unsupported, line, "floats are not supported"); }
    const bool starts_numeric = !rest.empty() && rest.front() >= '0' && rest.front() <= '9';
    const bool only_int_chars = std::ranges::all_of(rest, [](char ch) { return (ch >= '0' && ch <= '9') || ch == '_'; });
    if (starts_numeric && !only_int_chars) {
        const bool loose = std::ranges::all_of(tok, [](char ch) {
            return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' || ch == '.' ||
                ch == ':' || ch == '+' || ch == '-' || ch == ' ';
        });
        if (loose) { return fail(status::unsupported, line, "only decimal integers and strings are supported"); }
    }
    return fail(status::syntax_error, line, "malformed value");
}

// c.pos is on '['.
/** @brief Parse an array of strings. */
error parse_array(line_cursor& c, std::vector<std::string>& out) {
    ++c.pos;
    out.clear();
    std::string item;
    for (;;) {
        c.skip_ws();
        if (c.done() || c.peek() == '#') { return fail(status::unsupported, c.number, "multi-line arrays are not supported"); }
        if (c.peek() == ']') {
            ++c.pos;
            return {};
        }
        if (c.peek() == '"' || c.peek() == '\'') {
            if (const error e = parse_string(c, item); !e) { return e; }
            out.push_back(item);
        } else if (c.peek() == '[' || c.peek() == '{' || c.peek() == '+' || c.peek() == '-' || (c.peek() >= '0' && c.peek() <= '9') ||
                   c.peek() == 't' || c.peek() == 'f' || c.peek() == 'i' || c.peek() == 'n') {
            return fail(status::unsupported, c.number, "only arrays of strings are supported");
        } else {
            return fail(status::syntax_error, c.number, "malformed array");
        }
        c.skip_ws();
        if (c.peek() == ',') {
            ++c.pos;
            continue;
        }
        if (c.peek() == ']') {
            ++c.pos;
            return {};
        }
        if (c.done() || c.peek() == '#') { return fail(status::unsupported, c.number, "multi-line arrays are not supported"); }
        return fail(status::syntax_error, c.number, "malformed array");
    }
}

/** @brief Parse a value and record where it ends. */
error parse_value(line_cursor& c, value& out, std::size_t& value_end) {
    const char first = c.peek();
    if (first == '"' || first == '\'') {
        out.type = kind::string;
        if (const error e = parse_string(c, out.text); !e) { return e; }
    } else if (first == '[') {
        out.type = kind::string_array;
        if (const error e = parse_array(c, out.items); !e) { return e; }
    } else if (first == '{') {
        return fail(status::unsupported, c.number, "inline tables are not supported");
    } else {
        // A bare token runs to a comment or the end of the line.
        std::size_t end = c.pos;
        while (end < c.text.size() && c.text[end] != '#') {
            ++end;
        }
        std::size_t trimmed = end;
        while (trimmed > c.pos && is_ws(c.text[trimmed - 1])) {
            --trimmed;
        }
        const sv tok = c.text.substr(c.pos, trimmed - c.pos);
        if (tok.empty()) { return fail(status::syntax_error, c.number, "missing value"); }
        for (const char ch : tok) {
            if (is_forbidden_control(static_cast<unsigned char>(ch))) {
                return fail(status::syntax_error, c.number, "control character in value");
            }
        }
        out.type = kind::integer;
        std::int64_t n = 0;
        const sv unsigned_tok = (tok.front() == '+' || tok.front() == '-') ? tok.substr(1) : tok;
        const bool int_shaped = std::ranges::all_of(unsigned_tok, [](char ch) { return (ch >= '0' && ch <= '9') || ch == '_'; });
        if (int_shaped) {
            if (const error e = parse_integer(tok, c.number, n); !e) { return e; }
        } else {
            return classify_bare(tok, c.number);
        }
        out.number = n;
        c.pos = trimmed;
    }
    value_end = c.base + c.pos;
    return finish_line(c);
}

// Parses `dotted.key` at the cursor. Leaves the cursor after it.
/** @brief Parse a dotted key. */
error parse_key(line_cursor& c, std::string& key) {
    key.clear();
    for (;;) {
        const char ch = c.peek();
        if (ch == '"' || ch == '\'') { return fail(status::unsupported, c.number, "quoted keys are not supported"); }
        const std::size_t start = c.pos;
        while (!c.done() && is_bare_key_char(c.text[c.pos])) {
            ++c.pos;
        }
        if (c.pos == start) { return fail(status::syntax_error, c.number, "expected a key"); }
        key.append(c.text.substr(start, c.pos - start));
        const std::size_t after_segment = c.pos;
        c.skip_ws();
        if (c.peek() == '.') {
            if (c.pos != after_segment) { return fail(status::unsupported, c.number, "spaces around '.' in a key are not supported"); }
            ++c.pos;
            if (is_ws(c.peek())) {
                c.skip_ws();
                const char next = c.peek();
                if (is_bare_key_char(next) || next == '"' || next == '\'') {
                    return fail(status::unsupported, c.number, "spaces around '.' in a key are not supported");
                }
                return fail(status::syntax_error, c.number, "expected a key");
            }
            key += '.';
            continue;
        }
        return {};
    }
}

/** @brief Reject a key given twice. */
error check_keys(const document& doc) {
    std::set<std::string, std::less<>> seen;
    for (const auto& e : doc.entries) {
        if (!seen.insert(e.key).second) { return fail(status::duplicate_key, e.line, "key defined twice"); }
    }
    for (const auto& e : doc.entries) {
        for (std::size_t dot = e.key.find('.'); dot != std::string::npos; dot = e.key.find('.', dot + 1)) {
            if (seen.contains(sv(e.key).substr(0, dot))) {
                return fail(status::duplicate_key, e.line, "key is also the parent of another key");
            }
        }
    }
    return {};
}

/** @brief Parse the whole text into a document; parse() wraps it. */
error parse_impl(sv text, document& out) {
    if (const std::size_t bad = first_invalid_utf8(text); bad != sv::npos) {
        std::size_t line = 1;
        for (std::size_t i = 0; i < bad; ++i) {
            line += static_cast<std::size_t>(text[i] == '\n');
        }
        return fail(status::syntax_error, line, "invalid UTF-8");
    }

    std::size_t offset = 0;
    std::size_t number = 0;
    std::string key;
    while (offset <= text.size()) {
        ++number;
        std::size_t eol = text.find('\n', offset);
        const bool last = eol == sv::npos;
        if (last) { eol = text.size(); }
        sv line = text.substr(offset, eol - offset);
        if (!last && !line.empty() && line.back() == '\r') { line.remove_suffix(1); }

        line_cursor c{.text = line, .pos = 0, .base = offset, .number = number};
        c.skip_ws();
        if (c.done()) {
            // blank
        } else if (c.peek() == '#') {
            if (const error e = check_comment(c); !e) { return e; }
        } else if (c.peek() == '[') {
            return fail(status::unsupported, number, "tables are not supported");
        } else {
            entry en;
            en.line = number;
            if (const error e = parse_key(c, key); !e) { return e; }
            en.key = key;
            c.skip_ws();
            if (c.peek() != '=') { return fail(status::syntax_error, number, "expected '='"); }
            ++c.pos;
            c.skip_ws();
            en.value_begin = c.base + c.pos;
            if (const error e = parse_value(c, en.val, en.value_end); !e) { return e; }
            out.entries.push_back(std::move(en));
        }
        if (last) { break; }
        offset = eol + 1;
    }
    return check_keys(out);
}

// ---------------------------------------------------------------- writer ----

/** @brief Encode a string as a quoted value, escaping what must be. */
void encode_string(std::string& out, sv s) {
    out += '"';
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20 || c == 0x7f) {
                    char buf[8];
                    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): a fixed-width escape into a stack buffer
                    std::snprintf(buf, sizeof buf, "\\u%04X", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out += ch;
                }
        }
    }
    out += '"';
}

/** @brief Whether a dotted key can be written. */
bool valid_key(sv key) {
    if (key.empty()) { return false; }
    bool segment_empty = true;
    for (const char ch : key) {
        if (ch == '.') {
            if (segment_empty) { return false; }
            segment_empty = true;
        } else if (is_bare_key_char(ch)) {
            segment_empty = false;
        } else {
            return false;
        }
    }
    return !segment_empty;
}

/** @brief Encode a value as TOML text. */
bool encode_value(std::string& out, const value& v) {
    switch (v.type) {
        case kind::string:
            if (first_invalid_utf8(v.text) != sv::npos) { return false; }
            encode_string(out, v.text);
            return true;
        case kind::integer: out += std::to_string(v.number); return true;
        case kind::string_array: {
            out += '[';
            for (std::size_t i = 0; i < v.items.size(); ++i) {
                if (first_invalid_utf8(v.items[i]) != sv::npos) { return false; }
                if (i > 0) { out += ", "; }
                encode_string(out, v.items[i]);
            }
            out += ']';
            return true;
        }
    }
    return false;
}

/** @brief Apply the replacements, touching only their values; rewrite() wraps it. */
error rewrite_impl(sv text, std::span<const replacement> replacements, std::string& out) {
    document doc;
    if (const error e = parse_impl(text, doc); !e) { return e; }

    /** @brief One replacement located in the text. */
    struct edit {
        std::size_t begin, end;
        std::string with;
    };
    std::vector<edit> edits;
    std::string appended;
    const sv eol = [&] {
        const std::size_t nl = text.find('\n');
        return (nl != sv::npos && nl > 0 && text[nl - 1] == '\r') ? sv("\r\n") : sv("\n");
    }();

    std::set<std::string, std::less<>> done;
    for (const auto& r : replacements) {
        if (!valid_key(r.key)) { return fail(status::bad_argument, 0, "key can not be written"); }
        if (!done.insert(r.key).second) { return fail(status::duplicate_key, 0, "key replaced twice"); }
        std::string encoded;
        if (!encode_value(encoded, r.val)) { return fail(status::bad_argument, 0, "value can not be written"); }
        if (const entry* e = doc.find(r.key)) {
            edits.push_back({.begin = e->value_begin, .end = e->value_end, .with = std::move(encoded)});
        } else {
            appended += r.key;
            appended += " = ";
            appended += encoded;
            appended += eol;
        }
    }

    std::ranges::sort(edits, [](const edit& a, const edit& b) { return a.begin < b.begin; });
    out.clear();
    std::size_t at = 0;
    for (const auto& e : edits) {
        out.append(text.substr(at, e.begin - at));
        out += e.with;
        at = e.end;
    }
    out.append(text.substr(at));
    if (!appended.empty()) {
        if (!out.empty() && out.back() != '\n') { out.append(eol); }
        out += appended;
    }

    document check;
    if (const error e = parse_impl(out, check); !e) {
        out.clear();
        return e;
    }
    return {};
}

} // namespace

error parse(std::string_view text, document& out) noexcept {
    out.entries.clear();
    const error e = parse_impl(text, out);
    if (!e) { out.entries.clear(); }
    return e;
}

error rewrite(std::string_view text, std::span<const replacement> replacements, std::string& out) noexcept {
    const error e = rewrite_impl(text, replacements, out);
    if (!e) { out.clear(); }
    return e;
}

} // namespace blasius::toml
