// SPDX-License-Identifier: Apache-2.0
/**
 * @file provider_spec.cpp
 * @brief The Provider spec grammar: parse and format its text, in C++ and
 *        through the C ABI (blasius_provider_spec_parse(),
 *        blasius_provider_spec_format()).
 *
 * The grammar is in include/blasius/blasius_provider_spec.h. Parsing writes
 * every string into the caller's storage, so the C entry points never
 * allocate memory the caller must free.
 */
#include "provider_spec.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <limits>
#include <type_traits>

#include "c_enum.hpp"

namespace blasius {
namespace {

using sv = std::string_view;

// The C and C++ enums must agree numerically: the C wrappers cast between them.
static_assert(static_cast<int>(binding::preload) == BLASIUS_BINDING_PRELOAD);
static_assert(static_cast<int>(lapacke::adapter) == BLASIUS_LAPACKE_ADAPTER);
static_assert(static_cast<int>(cblas::adapter) == BLASIUS_CBLAS_ADAPTER);
static_assert(static_cast<int>(omp::none) == BLASIUS_OMP_NONE);
static_assert(static_cast<int>(threading::serial) == BLASIUS_THREADING_SERIAL);
static_assert(static_cast<int>(backend::cpu) == BLASIUS_BACKEND_CPU);
static_assert(static_cast<int>(fortran_returns::f2c) == BLASIUS_FORTRAN_RETURNS_F2C);

/** @brief An enum value and its word in the grammar. */
template <class E>
struct enum_name {
    sv text;
    E value;
};

constexpr std::array binding_names{
    enum_name<binding>{.text = "runtime_load", .value = binding::runtime_load},
    enum_name<binding>{.text = "dynamic_link", .value = binding::dynamic_link},
    enum_name<binding>{.text = "static_link",  .value = binding::static_link },
    enum_name<binding>{.text = "preload",      .value = binding::preload     },
};
constexpr std::array lapacke_names{
    enum_name<lapacke>{.text = "auto",    .value = lapacke::auto_  },
    enum_name<lapacke>{.text = "native",  .value = lapacke::native },
    enum_name<lapacke>{.text = "adapter", .value = lapacke::adapter},
};
constexpr std::array cblas_names{
    enum_name<cblas>{.text = "auto",    .value = cblas::auto_  },
    enum_name<cblas>{.text = "native",  .value = cblas::native },
    enum_name<cblas>{.text = "adapter", .value = cblas::adapter},
};
constexpr std::array omp_names{
    enum_name<omp>{.text = "gnu",   .value = omp::gnu  },
    enum_name<omp>{.text = "llvm",  .value = omp::llvm },
    enum_name<omp>{.text = "intel", .value = omp::intel},
    enum_name<omp>{.text = "none",  .value = omp::none },
};
constexpr std::array threading_names{
    enum_name<threading>{.text = "threaded", .value = threading::threaded},
    enum_name<threading>{.text = "serial",   .value = threading::serial  },
};
constexpr std::array backend_names{
    enum_name<backend>{.text = "cpu", .value = backend::cpu},
};
constexpr std::array fortran_returns_names{
    enum_name<fortran_returns>{.text = "gnu",   .value = fortran_returns::gnu  },
    enum_name<fortran_returns>{.text = "intel", .value = fortran_returns::intel},
    enum_name<fortran_returns>{.text = "f2c",   .value = fortran_returns::f2c  },
};

/** @brief The enum value a word names, from a table. */
template <class E, std::size_t N>
bool find_enum(const std::array<enum_name<E>, N>& tbl, sv text, E& out) {
    for (const auto& e : tbl) {
        if (e.text == text) {
            out = e.value;
            return true;
        }
    }
    return false;
}

/** @brief The word an enum value has in the grammar. */
template <class E, std::size_t N>
sv enum_text(const std::array<enum_name<E>, N>& tbl, E v) {
    for (const auto& e : tbl) {
        if (e.value == v) { return e.text; }
    }
    return {};
}

/** @brief Whether text holds a control character (never valid in a spec). */
bool has_control(sv s) {
    return std::ranges::any_of(s, [](char ch) {
        const auto c = static_cast<unsigned char>(ch);
        return c < 0x20 || c == 0x7f;
    });
}

/** @brief Whether text is a provider word. */
bool is_word(sv s) {
    if (s.empty()) { return false; }
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        const bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        // '@': `word@<object file name>`, a duplicate static registration (ADR 0003).
        const bool rest = (c >= '0' && c <= '9') || c == '.' || c == '+' || c == '-' || c == '@';
        if (!alpha && (i <= 0 || !rest)) { return false; }
    }
    return true;
}

// A string value the grammar can carry: no control bytes, and no trailing
// backslash (it would fuse with the following comma into an escape).
bool is_text_value(sv s) { return !has_control(s) && (s.empty() || s.back() != '\\'); }

bool is_path(sv s) { return s.find('/') != sv::npos && !s.starts_with("lib=") && is_text_value(s); }
bool is_leaf(sv s) { return lib_key_supported && !s.empty() && s.find('/') == sv::npos && is_text_value(s); }

// ---------------------------------------------------------------- parse ----

// Where one parsed string lives in the storage buffer.
/** @brief Where one parsed string landed in the caller's storage. */
struct slot {
    bool set = false;
    std::size_t off = 0;
    std::size_t len = 0;
};

/** @brief The parse so far: every field, as storage slots. */
struct parsed {
    slot name, path, lib, prefix, suffix, fortran_prefix, fortran_suffix;
    blasius::binding binding{};
    blasius::lapacke lapacke{};
    blasius::omp omp{};
    blasius::threading threading{};
    blasius::backend backend{};
    blasius::fortran_returns fortran_returns{};
    blasius::cblas cblas{};
    bool binding_set = false, lapacke_set = false, omp_set = false, threading_set = false, backend_set = false, fortran_returns_set = false,
         cblas_set = false;
};

// Appends unescaped strings to the caller's buffer, counting what does not fit.
/** @brief Writes unescaped strings into the caller's storage, counting what it needs even when full. */
struct sink {
    char* buf{nullptr};
    std::size_t cap{0};
    std::size_t used = 0;

    // Unescape `raw` ("\," becomes ",") into the buffer, NUL-terminated.
    slot put(sv raw) {
        slot s;
        s.set = true;
        s.off = used;
        const std::size_t start = used;
        for (std::size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == ',') { ++i; }
            if (used < cap) { buf[used] = raw[i]; }
            ++used;
        }
        s.len = used - start;
        if (used < cap) { buf[used] = '\0'; }
        ++used;
        return s;
    }
};

// Unescaped form of a raw token, for validation, without allocating: only the
// escape count changes the length, so validation runs on the raw bytes where
// that is equivalent and on a counted copy where it is not.
bool token_has_control(sv raw) { return has_control(raw); }

bool raw_ends_in_backslash(sv raw) {
    // "a\\," never reaches here (the scanner consumed it), so a trailing
    // backslash on a token is a literal one.
    return !raw.empty() && raw.back() == '\\';
}

bool unescaped_contains_slash(sv raw) { return raw.find('/') != sv::npos; }

using step = expected<void, status>;

/** @brief Apply one `key=value` to the parse. */
step parse_key(parsed& p, sink& out, sv key, sv raw_value) {
    const auto text_field = [&](slot& dst) -> step {
        if (dst.set) { return unexpected(status::bad_value); } // duplicate key
        if (token_has_control(raw_value) || raw_ends_in_backslash(raw_value)) { return unexpected(status::bad_value); }
        dst = out.put(raw_value);
        return {};
    };
    const auto enum_field = [&](auto& tbl, auto& dst, bool& is_set_flag) -> step {
        if (is_set_flag) { return unexpected(status::bad_value); }
        if (!find_enum(tbl, raw_value, dst)) { return unexpected(status::bad_value); }
        is_set_flag = true;
        return {};
    };

    if (key == "prefix") { return text_field(p.prefix); }
    if (key == "suffix") { return text_field(p.suffix); }
    if (key == "fortran_prefix") { return text_field(p.fortran_prefix); }
    if (key == "fortran_suffix") { return text_field(p.fortran_suffix); }
    if (key == "binding") { return enum_field(binding_names, p.binding, p.binding_set); }
    if (key == "lapacke") { return enum_field(lapacke_names, p.lapacke, p.lapacke_set); }
    if (key == "omp") { return enum_field(omp_names, p.omp, p.omp_set); }
    if (key == "threading") { return enum_field(threading_names, p.threading, p.threading_set); }
    if (key == "backend") { return enum_field(backend_names, p.backend, p.backend_set); }
    if (key == "fortran_returns") { return enum_field(fortran_returns_names, p.fortran_returns, p.fortran_returns_set); }
    if (key == "cblas") { return enum_field(cblas_names, p.cblas, p.cblas_set); }
    return unexpected(status::unknown_key);
}

// Parse into the caller's fixed buffer. `needed` is what the strings take,
// set on success and on buffer_too_small so a C caller can retry; it stays an
// out-parameter because it is reported alongside an error.
/** @brief Parse spec text into `storage`; the C and C++ entry points share it. */
expected<provider_spec, status> parse_impl(sv text, char* storage, std::size_t cap, std::size_t& needed) noexcept {
    needed = 0;
    if (text.find('\0') != sv::npos) { return unexpected(status::bad_value); }

    parsed p;
    sink out{.buf = storage, .cap = cap};
    bool have_identity = false;

    std::size_t pos = 0;
    for (bool head = true;; head = false) {
        // Scan to the next comma that is not escaped.
        std::size_t i = pos;
        while (i < text.size()) {
            if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == ',') {
                i += 2;
            } else if (text[i] == ',') {
                break;
            } else {
                ++i;
            }
        }
        const sv raw = text.substr(pos, i - pos);

        if (head) {
            if (raw.starts_with("lib=")) {
                const sv leaf = raw.substr(4);
                if (!lib_key_supported || leaf.empty() || unescaped_contains_slash(leaf) || token_has_control(leaf) ||
                    raw_ends_in_backslash(leaf)) {
                    return unexpected(status::bad_value);
                }
                p.lib = out.put(leaf);
                have_identity = true;
            } else if (unescaped_contains_slash(raw)) {
                if (token_has_control(raw) || raw_ends_in_backslash(raw)) { return unexpected(status::bad_value); }
                p.path = out.put(raw);
                have_identity = true;
            } else if (!raw.empty() && raw.find('=') == sv::npos) {
                if (!is_word(raw)) { return unexpected(status::bad_value); }
                p.name = out.put(raw);
                have_identity = true;
            } else if (!raw.empty()) {
                // "key=value" in head position: no identity, but still checked.
                const std::size_t eq = raw.find('=');
                if (auto st = parse_key(p, out, raw.substr(0, eq), raw.substr(eq + 1)); !st) { return unexpected(st.error()); }
            }
        } else {
            const std::size_t eq = raw.find('=');
            if (eq == sv::npos) { return unexpected(status::bad_value); }
            if (auto st = parse_key(p, out, raw.substr(0, eq), raw.substr(eq + 1)); !st) { return unexpected(st.error()); }
        }

        if (i >= text.size()) { break; }
        pos = i + 1;
    }

    if (!have_identity) { return unexpected(status::incomplete_identity); }
    needed = out.used;
    if (out.used > cap) { return unexpected(status::buffer_too_small); }

    // NOLINTNEXTLINE(clang-analyzer-core.NullPointerArithm): a null storage has cap 0, so every slot is at offset 0
    const auto view = [&](const slot& s) { return s.set ? sv(storage + s.off, s.len) : sv{}; };
    provider_spec result;
    result.name = view(p.name);
    result.path = view(p.path);
    result.lib = view(p.lib);
    result.prefix = view(p.prefix);
    result.suffix = view(p.suffix);
    result.fortran_prefix = view(p.fortran_prefix);
    result.fortran_suffix = view(p.fortran_suffix);
    result.binding = p.binding;
    result.lapacke = p.lapacke;
    result.omp = p.omp;
    result.threading = p.threading;
    result.backend = p.backend;
    result.fortran_returns = p.fortran_returns;
    result.cblas = p.cblas;
    return result;
}

// --------------------------------------------------------------- format ----

// Escaped output into a caller buffer, counting what does not fit.
/** @brief Writes spec text into a buffer, counting what it needs even when full. */
struct writer {
    char* buf{nullptr};
    std::size_t cap{0};
    std::size_t used = 0;

    void put(char c) {
        if (used < cap) { buf[used] = c; }
        ++used;
    }
    void put(sv s) {
        for (const char c : s) {
            put(c);
        }
    }
    void put_escaped(sv s) {
        for (const char c : s) {
            if (c == ',') { put('\\'); }
            put(c);
        }
    }
};

// Write into the caller's fixed buffer; `needed` (with the NUL) on success and
// on buffer_too_small. Kept as status plus out-parameter: the C layer's
// buffer-and-retry contract reports `needed` alongside the error.
/** @brief Format a spec as text; the C and C++ entry points share it. */
status format_impl(const provider_spec& s, char* buf, std::size_t cap, std::size_t& needed) noexcept {
    needed = 0;
    const int identities = static_cast<int>(is_set(s.name)) + static_cast<int>(is_set(s.path)) + static_cast<int>(is_set(s.lib));
    if (identities == 0) { return status::incomplete_identity; }
    if (identities > 1) { return status::bad_value; }
    if (is_set(s.name) && !is_word(s.name)) { return status::bad_value; }
    if (is_set(s.path) && !is_path(s.path)) { return status::bad_value; }
    if (is_set(s.lib) && !is_leaf(s.lib)) { return status::bad_value; }
    for (const sv v : {s.prefix, s.suffix, s.fortran_prefix, s.fortran_suffix}) {
        if (is_set(v) && !is_text_value(v)) { return status::bad_value; }
    }

    // The enum values must be spellable.
    if ((s.binding != binding::unset && enum_text(binding_names, s.binding).empty()) ||
        (s.lapacke != lapacke::unset && enum_text(lapacke_names, s.lapacke).empty()) ||
        (s.omp != omp::unset && enum_text(omp_names, s.omp).empty()) ||
        (s.threading != threading::unset && enum_text(threading_names, s.threading).empty()) ||
        (s.backend != backend::unset && enum_text(backend_names, s.backend).empty()) ||
        (s.fortran_returns != fortran_returns::unset && enum_text(fortran_returns_names, s.fortran_returns).empty()) ||
        (s.cblas != cblas::unset && enum_text(cblas_names, s.cblas).empty())) {
        return status::bad_value;
    }

    writer w{.buf = buf, .cap = cap};
    if (is_set(s.name)) {
        w.put(s.name);
    } else if (is_set(s.path)) {
        w.put_escaped(s.path);
    } else {
        w.put("lib=");
        w.put_escaped(s.lib);
    }
    const auto text_key = [&](sv key, sv v) {
        if (!is_set(v)) { return; }
        w.put(',');
        w.put(key);
        w.put('=');
        w.put_escaped(v);
    };
    const auto enum_key = [&](sv key, sv v) {
        if (v.empty()) { return; }
        w.put(',');
        w.put(key);
        w.put('=');
        w.put(v);
    };
    text_key("prefix", s.prefix);
    text_key("suffix", s.suffix);
    text_key("fortran_prefix", s.fortran_prefix);
    text_key("fortran_suffix", s.fortran_suffix);
    enum_key("binding", enum_text(binding_names, s.binding));
    enum_key("lapacke", enum_text(lapacke_names, s.lapacke));
    enum_key("omp", enum_text(omp_names, s.omp));
    enum_key("threading", enum_text(threading_names, s.threading));
    enum_key("backend", enum_text(backend_names, s.backend));
    enum_key("fortran_returns", enum_text(fortran_returns_names, s.fortran_returns));
    enum_key("cblas", enum_text(cblas_names, s.cblas));
    w.put('\0');

    needed = w.used;
    if (w.used > cap) {
        if (cap > 0) { buf[0] = '\0'; }
        return status::buffer_too_small;
    }
    return status::ok;
}

// ----------------------------------------------------------- C boundary ----

sv cstr(const char* p) { return (p != nullptr) ? sv(p) : sv{}; }

// Views produced by parse_impl point at NUL-terminated strings in storage.
const char* to_cstr(sv s) { return is_set(s) ? s.data() : nullptr; }

} // namespace

bool is_provider_word(std::string_view s) noexcept { return is_word(s); }

namespace {

/**
 * @brief A C spec field as the spec's one-byte enum, read as the caller's int (c_value).
 *
 * A value that does not fit the byte becomes the byte's largest value, which names nothing, so
 * validation refuses it as BAD_VALUE; plain narrowing would let 257 pass as 1 (`runtime_load`).
 */
template <class E, class C>
[[nodiscard]] constexpr E from_c_enum(const C& c) noexcept {
    using U = std::underlying_type_t<E>;
    const int v = c_value(c);
    constexpr int kNone = std::numeric_limits<U>::max();
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): an unnamed value on purpose, so validation refuses it; E has a fixed underlying type, so the cast is defined
    return static_cast<E>(v >= 0 && v < kNone ? v : kNone);
}

} // namespace

provider_spec from_c(const blasius_provider_spec& c) noexcept {
    provider_spec s;
    s.name = cstr(c.name);
    s.path = cstr(c.path);
    s.lib = cstr(c.lib);
    s.prefix = cstr(c.prefix);
    s.suffix = cstr(c.suffix);
    s.fortran_prefix = cstr(c.fortran_prefix);
    s.fortran_suffix = cstr(c.fortran_suffix);
    s.binding = from_c_enum<blasius::binding>(c.binding);
    s.lapacke = from_c_enum<blasius::lapacke>(c.lapacke);
    s.omp = from_c_enum<blasius::omp>(c.omp);
    s.threading = from_c_enum<blasius::threading>(c.threading);
    s.backend = from_c_enum<blasius::backend>(c.backend);
    s.fortran_returns = from_c_enum<blasius::fortran_returns>(c.fortran_returns);
    s.cblas = from_c_enum<blasius::cblas>(c.cblas);
    return s;
}

// ------------------------------------------------------------- C++ API ----

expected<provider_spec, status> provider_spec::parse(std::string_view text, std::string& storage) noexcept {
    // Unescaping never grows a string, and each string's NUL replaces the
    // separator or key text that preceded it, so text.size() + 1 always fits.
    storage.assign(text.size() + 1, '\0');
    std::size_t needed = 0;
    return parse_impl(text, storage.data(), storage.size(), needed);
}

expected<std::string, status> provider_spec::format() const noexcept {
    std::size_t needed = 0;
    if (const status st = format_impl(*this, nullptr, 0, needed); st != status::buffer_too_small) { return unexpected(st); }
    std::string out(needed, '\0');
    if (const status st = format_impl(*this, out.data(), out.size(), needed); st != status::ok) { return unexpected(st); }
    out.pop_back(); // the NUL
    return out;
}

std::string provider_spec::to_string() const { return format().value_or(std::string{}); }

bool operator==(const provider_spec& a, const provider_spec& b) noexcept {
    const auto same = [](sv x, sv y) { return is_set(x) == is_set(y) && x == y; };
    return same(a.name, b.name) && same(a.path, b.path) && same(a.lib, b.lib) && same(a.prefix, b.prefix) && same(a.suffix, b.suffix) &&
        same(a.fortran_prefix, b.fortran_prefix) && same(a.fortran_suffix, b.fortran_suffix) && a.binding == b.binding &&
        a.lapacke == b.lapacke && a.omp == b.omp && a.threading == b.threading && a.backend == b.backend &&
        a.fortran_returns == b.fortran_returns && a.cblas == b.cblas;
}

} // namespace blasius

// ------------------------------------------------------------- C layer ----

extern "C" {

blasius_status blasius_provider_spec_parse(const char* text, blasius_provider_spec* out, char* storage, size_t cap, size_t* needed) {
    if (needed != nullptr) { *needed = 0; }
    if (out == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
    *out = blasius_provider_spec{};

    std::size_t need = 0;
    const auto parsed = blasius::parse_impl(blasius::cstr(text), storage, (storage != nullptr) ? cap : 0, need);
    if (needed != nullptr) { *needed = need; }
    if (!parsed) { return static_cast<blasius_status>(parsed.error()); }
    const blasius::provider_spec& spec = *parsed;

    out->name = blasius::to_cstr(spec.name);
    out->path = blasius::to_cstr(spec.path);
    out->lib = blasius::to_cstr(spec.lib);
    out->prefix = blasius::to_cstr(spec.prefix);
    out->suffix = blasius::to_cstr(spec.suffix);
    out->fortran_prefix = blasius::to_cstr(spec.fortran_prefix);
    out->fortran_suffix = blasius::to_cstr(spec.fortran_suffix);
    out->binding = static_cast<blasius_binding>(spec.binding);
    out->lapacke = static_cast<blasius_lapacke>(spec.lapacke);
    out->omp = static_cast<blasius_omp>(spec.omp);
    out->threading = static_cast<blasius_threading>(spec.threading);
    out->backend = static_cast<blasius_backend>(spec.backend);
    out->fortran_returns = static_cast<blasius_fortran_returns>(spec.fortran_returns);
    out->cblas = static_cast<blasius_cblas>(spec.cblas);
    return BLASIUS_STATUS_OK;
}

blasius_status blasius_provider_spec_format(const blasius_provider_spec* spec, char* buf, size_t cap, size_t* needed) {
    if (needed != nullptr) { *needed = 0; }
    if (spec == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
    std::size_t need = 0;
    const auto st = blasius::format_impl(blasius::from_c(*spec), buf, (buf != nullptr) ? cap : 0, need);
    if (needed != nullptr) { *needed = need; }
    return static_cast<blasius_status>(st);
}

} // extern "C"
