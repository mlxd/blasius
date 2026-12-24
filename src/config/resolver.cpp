// SPDX-License-Identifier: Apache-2.0
/**
 * @file resolver.cpp
 * @brief The resolver core: request storage, the merge and the public setters.
 */
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

#include "build_config.hpp"
#include "logging.hpp"
#include "provider_config.hpp"
#include "resolver_impl.hpp"

#ifdef __APPLE__
#include <unistd.h>
#endif
#if __has_include(<dlfcn.h>)
#include <dlfcn.h>
#define BLASIUS_HAVE_DLADDR 1
#endif
#if defined(__x86_64__) && __has_include(<cpuid.h>)
#include <cpuid.h>
#define BLASIUS_HAVE_CPUID 1
#endif

namespace blasius::config {

// ---------------------------------------------------------------------------
// Names and small public helpers

const char* to_string(surface s) noexcept { return s == surface::dense ? "dense" : "sparse"; }
const char* to_string(width w) noexcept { return w == width::lp64 ? "lp64" : "ilp64"; }

const char* to_string(source s) noexcept {
    switch (s) {
        case source::application: return "application";
        case source::env: return "env";
        case source::file: return "file";
        case source::consumer_default: return "consumer_default";
        case source::default_search: return "default_search";
        case source::auto_: return "auto";
    }
    return "?";
}

const char* to_string(field f) noexcept {
    switch (f) {
        case field::provider: return "provider";
        case field::baseline: return "baseline";
        case field::auto_order: return "auto_order";
        case field::threads: return "threads";
        case field::on_missing: return "on_missing";
        case field::nancheck: return "nancheck";
        case field::row_major: return "row_major";
        case field::load: return "load";
        case field::log: return "log";
        case field::preload: return "preload";
        case field::default_width: return "default_width";
        case field::adapter_pin_libs: return "adapter_pin_libs";
        case field::sparse_on_missing: return "sparse.on_missing";
        case field::fortran_unserved: return "fortran.unserved";
    }
    return "?";
}

const char* to_string(sparse_on_missing v) noexcept {
    switch (v) {
        case sparse_on_missing::baseline: return "baseline";
        case sparse_on_missing::abort: return "abort";
        case sparse_on_missing::status: return "status";
    }
    return "?";
}

const char* to_string(fortran_unserved v) noexcept {
    switch (v) {
        case fortran_unserved::info: return "info";
        case fortran_unserved::abort: return "abort";
    }
    return "?";
}

sparse_on_missing process_config::sparse_choice() const noexcept {
    if (sparse_on_missing.value) { return *sparse_on_missing.value; }
    return on_missing.value == blasius::config::on_missing::abort ? blasius::config::sparse_on_missing::abort
                                                                  : blasius::config::sparse_on_missing::baseline;
}

const char* to_string(shadowed_request::reason r) noexcept {
    switch (r) {
        case shadowed_request::reason::lower_tier: return "lower_tier";
        case shadowed_request::reason::conflict: return "conflict";
        case shadowed_request::reason::late: return "late";
        case shadowed_request::reason::rejected: return "rejected";
    }
    return "?";
}

std::string caller_info::describe() const {
    if (object.empty()) { return file; }
    if (file.empty()) { return object; }
    return object + " (" + file + ")";
}

/** @brief The object a return address lies in (`dladdr`), as a caller. */
caller_info caller_from_address(const void* address) {
#ifdef BLASIUS_HAVE_DLADDR
    Dl_info info{};
    if (address != nullptr && dladdr(address, &info) != 0 && info.dli_fname != nullptr) {
        return caller_info{.object = info.dli_fname, .file = {}};
    }
#else
    (void)address;
#endif
    return {};
}

// The library's one environment reader. getenv is mt-unsafe only against a
// concurrent setenv/putenv; BLASius writes the environment nowhere but the
// load-time instance marker (instance_guard.cpp), and a consumer that
// writes it while BLASius reads configuration races in libc whatever BLASius
// does. secure_getenv is outside concurrency-mt-unsafe's list; the macOS and
// Windows getenv calls below are exempted for the same reason.
const char* secure_env(const char* name) noexcept {
#ifdef __APPLE__
    if (issetugid() != 0) { return nullptr; }
    return std::getenv(name); // BLASIUS_ALLOW_GETENV NOLINT(concurrency-mt-unsafe): after issetugid(); see secure_env's comment
#elif defined(_WIN32)
    return std::getenv(name); // BLASIUS_ALLOW_GETENV NOLINT(concurrency-mt-unsafe): no setuid on Windows; see secure_env's comment
#else
    return ::secure_getenv(name);
#endif
}

std::optional<presets::Platform> resolver_options::default_platform() noexcept { return hostPlatform(); }

cpu_vendor resolver_options::detect_cpu_vendor() noexcept {
#ifdef BLASIUS_HAVE_CPUID
    unsigned eax = 0;
    unsigned ebx = 0;
    unsigned ecx = 0;
    unsigned edx = 0;
    if (__get_cpuid(0, &eax, &ebx, &ecx, &edx) != 0) {
        char v[13];
        std::memcpy(v, &ebx, 4);
        std::memcpy(v + 4, &edx, 4);
        std::memcpy(v + 8, &ecx, 4);
        v[12] = '\0';
        if (std::string_view{v} == "GenuineIntel") { return cpu_vendor::intel; }
        if (std::string_view{v} == "AuthenticAMD") { return cpu_vendor::amd; }
    }
#endif
    return cpu_vendor::other;
}

std::optional<std::string_view> build_auto_order() noexcept {
    // -DBLASIUS_AUTO_ORDER=<words>, checked word by word at configure time.
    return build::kAutoOrderOverride;
}

std::optional<std::string_view> build_config_dir() noexcept { return build::kConfigDir; }

std::vector<std::string_view> default_auto_order(surface s, std::optional<presets::Platform> platform, cpu_vendor vendor,
                                                 std::optional<std::string_view> build) {
    if (s != surface::dense || !platform) { return {}; }
    if (build && platform == resolver_options::default_platform()) {
        // A build is for one platform: its order replaces that platform's
        // row, every cpu vendor's. Empty empties it.
        std::vector<std::string_view> out;
        for (std::string_view rest = *build; !rest.empty();) {
            const auto comma = rest.find(',');
            if (const auto w = rest.substr(0, comma); !w.empty()) { out.push_back(w); }
            rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
        }
        return out;
    }
    switch (*platform) {
        case presets::Platform::LinuxX8664:
            if (vendor == cpu_vendor::intel) { return {"mkl"}; }
            if (vendor == cpu_vendor::amd) { return {"aocl", "mkl"}; }
            return {};
        case presets::Platform::LinuxAarch64: return {"armpl"};
        case presets::Platform::MacosArm64: return {"accelerate"};
        case presets::Platform::MacosX8664: return {};
    }
    return {};
}

// ---------------------------------------------------------------------------
// owned_spec

owned_spec& owned_spec::operator=(const owned_spec& o) {
    if (this != &o) {
        name = o.name;
        path = o.path;
        lib = o.lib;
        prefix = o.prefix;
        suffix = o.suffix;
        fortran_prefix = o.fortran_prefix;
        fortran_suffix = o.fortran_suffix;
        binding = o.binding;
        lapacke = o.lapacke;
        omp = o.omp;
        threading = o.threading;
        backend = o.backend;
        fortran_returns = o.fortran_returns;
        cblas = o.cblas;
    }
    return *this;
}

void owned_spec::assign(const provider_spec& s) {
    const auto own = [](std::string_view v) -> std::optional<std::string> {
        if (!is_set(v)) { return std::nullopt; }
        return std::string(v);
    };
    name = own(s.name);
    path = own(s.path);
    lib = own(s.lib);
    prefix = own(s.prefix);
    suffix = own(s.suffix);
    fortran_prefix = own(s.fortran_prefix);
    fortran_suffix = own(s.fortran_suffix);
    binding = s.binding;
    lapacke = s.lapacke;
    omp = s.omp;
    threading = s.threading;
    backend = s.backend;
    fortran_returns = s.fortran_returns;
    cblas = s.cblas;
}

expected<owned_spec, status> owned_spec::parse(std::string_view text) {
    std::string storage;
    return provider_spec::parse(text, storage).transform([](const provider_spec& spec) { return owned_spec(spec); });
}

provider_spec owned_spec::view() const noexcept {
    const auto sv = [](const std::optional<std::string>& o) { return o ? std::string_view{*o} : std::string_view{}; };
    provider_spec p;
    p.name = sv(name);
    p.path = sv(path);
    p.lib = sv(lib);
    p.prefix = sv(prefix);
    p.suffix = sv(suffix);
    p.fortran_prefix = sv(fortran_prefix);
    p.fortran_suffix = sv(fortran_suffix);
    p.binding = binding;
    p.lapacke = lapacke;
    p.omp = omp;
    p.threading = threading;
    p.backend = backend;
    p.fortran_returns = fortran_returns;
    p.cblas = cblas;
    return p;
}

std::string owned_spec::to_string() const { return view().to_string(); }

// ---------------------------------------------------------------------------
// Keys

namespace detail {

std::string key_name(field f, surface s, level lv, width w) {
    if (!is_slot_field(f)) { return to_string(f); }
    std::string k = to_string(s);
    if (lv == level::specific) {
        k += '.';
        k += to_string(w);
    } else if (lv == level::all) {
        k += ".all";
    }
    k += '.';
    k += to_string(f);
    return k;
}

std::string env_name_of(std::string_view key) {
    std::string n = "BLASIUS_";
    for (const char c : key) {
        n += (c == '.') ? '_' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return n;
}

const std::vector<key_def>& key_table() {
    static const std::vector<key_def> table = [] {
        std::vector<key_def> t;
        const field slot_fields[] = {field::provider, field::baseline, field::auto_order};
        for (const surface s : {surface::dense, surface::sparse}) {
            struct form {
                level lv;
                width w;
            };
            const form forms[] = {
                {.lv = level::specific,  .w = width::lp64 },
                {.lv = level::specific,  .w = width::ilp64},
                {.lv = level::widthless, .w = width::lp64 },
                {.lv = level::all,       .w = width::lp64 },
            };
            for (const form& fm : forms) {
                for (const field f : slot_fields) {
                    std::string key = key_name(f, s, fm.lv, fm.w);
                    t.push_back({.f = f, .surf = s, .lv = fm.lv, .wid = fm.w, .key = key, .env_name = env_name_of(key)});
                }
            }
        }
        for (const field f : {
                 field::threads,
                 field::on_missing,
                 field::sparse_on_missing,
                 field::fortran_unserved,
                 field::nancheck,
                 field::row_major,
                 field::load,
                 field::log,
                 field::preload,
                 field::default_width,
                 field::adapter_pin_libs,
             }) {
            std::string key = to_string(f);
            t.push_back(
                {.f = f, .surf = surface::dense, .lv = level::specific, .wid = width::lp64, .key = key, .env_name = env_name_of(key)});
        }
        return t;
    }();
    return table;
}

const key_def* find_key(std::string_view key) {
    for (const auto& k : key_table()) {
        if (k.key == key) { return &k; }
    }
    return nullptr;
}

std::vector<std::string> split_commas(std::string_view text) {
    std::vector<std::string> out;
    if (text.empty()) { return out; }
    std::size_t begin = 0;
    for (;;) {
        const std::size_t comma = text.find(',', begin);
        out.emplace_back(text.substr(begin, comma == std::string_view::npos ? comma : comma - begin));
        if (comma == std::string_view::npos) { break; }
        begin = comma + 1;
    }
    return out;
}

bool is_provider_word(std::string_view w) {
    if (w.empty()) { return false; }
    for (const char c : w) {
        if (c == ',' || c == '=' || c == '/' || (std::isspace(static_cast<unsigned char>(c)) != 0)) { return false; }
    }
    std::string storage;
    const auto s = provider_spec::parse(w, storage);
    return s && is_set(s->name) && s->name == w;
}

// ---------------------------------------------------------------------------
// Validation and canonical text

namespace {
constexpr const char* kNoLibKey = "lib= is not accepted on this platform; name the provider by word or full path";
} // namespace

/** @brief Validate a Provider spec for `provider` or `baseline`, giving its canonical text. */
expected<std::string, rejection> check_spec(const provider_spec& spec, bool is_baseline, level lv, bool lib_ok) {
    const auto refuse = [](status code, const char* why) { return unexpected(rejection{.code = code, .why = why}); };
    const int identities = static_cast<int>(is_set(spec.name)) + static_cast<int>(is_set(spec.path)) + static_cast<int>(is_set(spec.lib));
    if (identities == 0) { return refuse(status::incomplete_identity, "no provider name, path or lib is stated"); }
    if (identities > 1) { return refuse(status::bad_value, "a provider spec states one of name, path and lib"); }
    if (is_set(spec.lib) && !lib_ok) { return refuse(status::bad_value, kNoLibKey); }
    if (lv == level::all && (is_set(spec.path) || is_set(spec.lib))) {
        return refuse(status::bad_value,
                      "a path names one library, so it can not serve both widths with one mangling; set the LP64 and "
                      "ILP64 providers separately");
    }
    if (is_baseline && is_set(spec.name) && spec.name == "auto") { return refuse(status::bad_value, "auto is not a baseline provider"); }
    if (is_set(spec.name) && spec.name == "auto") {
        // Each word auto tries carries its own name decoration, so a decoration
        // key on auto can never mean one thing; refused like path= on auto.
        // The keys that pass through (threading=, omp=,
        // binding=, lapacke=, cblas=) are left alone.
        using decoration = std::pair<std::string_view provider_spec::*, const char*>;
        static constexpr decoration decorations[] = {
            {&provider_spec::prefix,         "prefix= is not accepted on auto: each word it tries carries its own name decoration"        },
            {&provider_spec::suffix,         "suffix= is not accepted on auto: each word it tries carries its own name decoration"        },
            {&provider_spec::fortran_prefix, "fortran_prefix= is not accepted on auto: each word it tries carries its own name decoration"},
            {&provider_spec::fortran_suffix, "fortran_suffix= is not accepted on auto: each word it tries carries its own name decoration"},
        };
        for (const auto& [member, why] : decorations) {
            if (is_set(spec.*member)) { return refuse(status::bad_value, why); }
        }
    }
    return spec.format().transform_error([](status st) {
        return rejection{
            .code = st == status::incomplete_identity ? status::incomplete_identity : status::bad_value,
            .why = "the provider spec can not be written as text",
        };
    });
}

/** @brief Validate spec text for `provider` or `baseline`, giving its canonical text. */
expected<std::string, rejection> canon_provider_text(std::string_view text, bool is_baseline, level lv, bool lib_ok) {
    // Where the build has no lib=, the parser refuses it too, without saying why.
    if (!lib_ok && text.starts_with("lib=")) { return unexpected(rejection{.code = status::bad_value, .why = kNoLibKey}); }
    std::string storage;
    return provider_spec::parse(text, storage)
        .transform_error([](status st) {
            return rejection{
                .code = st,
                // NOLINTBEGIN(readability-avoid-nested-conditional-operator): one condition per arm, read as a table
                .why = st == status::incomplete_identity ? "no provider name, path or lib is stated"
                    : st == status::unknown_key          ? "unknown key in the provider spec"
                                                         : "not a valid provider spec",
                // NOLINTEND(readability-avoid-nested-conditional-operator)
            };
        })
        .and_then([&](const provider_spec& spec) { return check_spec(spec, is_baseline, lv, lib_ok); });
}

namespace {

/** @brief Validate a word against a field's allowed words. */
expected<std::string, rejection> canon_enum(std::string_view text, std::initializer_list<std::string_view> allowed) {
    for (const auto a : allowed) {
        if (text == a) { return std::string(a); }
    }
    std::string why = "expected one of:";
    for (const auto a : allowed) {
        why += ' ';
        why += a;
    }
    return unexpected(rejection{.code = status::bad_value, .why = std::move(why)});
}

} // namespace

/** @brief Validate the text of a field other than provider and baseline. */
expected<std::string, rejection> canon_other(field f, std::string_view text) {
    const auto refuse = [](const char* why) { return unexpected(rejection{.code = status::bad_value, .why = why}); };
    switch (f) {
        case field::threads: {
            std::int64_t n = 0;
            const auto [p, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
            if (ec != std::errc{} || p != text.data() + text.size() || n < 0 || n > INT32_MAX) {
                return refuse("expected a whole number of threads, 0 or more");
            }
            return std::to_string(n);
        }
        case field::on_missing: return canon_enum(text, {"baseline", "abort"});
        case field::sparse_on_missing: return canon_enum(text, {"baseline", "abort", "status"});
        case field::fortran_unserved: return canon_enum(text, {"info", "abort"});
        case field::nancheck: return canon_enum(text, {"on", "off"});
        case field::row_major: return canon_enum(text, {"exact", "fast"});
        case field::load: return canon_enum(text, {"lazy", "eager"});
        case field::default_width: return canon_enum(text, {"lp64", "ilp64"});
        case field::log: {
            if (text.empty()) { return refuse("expected a log level"); }
            for (const char c : text) {
                if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) { return refuse("control characters in the log value"); }
            }
            return std::string(text);
        }
        case field::preload: {
            unsigned flags = 0;
            for (const auto& w : split_commas(text)) {
                if (w == "named") {
                    flags |= preload_named;
                } else if (w == "global") {
                    flags |= preload_global;
                } else if (w == "none") {
                    // no flags
                } else {
                    return refuse("expected a list of: named global none");
                }
            }
            if (text.empty()) { return refuse("expected a list of: named global none"); }
            std::string canon;
            if ((flags & preload_named) != 0) { canon += "named"; }
            if ((flags & preload_global) != 0) { canon += canon.empty() ? "global" : ",global"; }
            if (canon.empty()) { canon = "none"; }
            return canon;
        }
        case field::adapter_pin_libs: {
            // An empty value is an empty list: it clears what a lower source set.
            for (const auto& path : split_commas(text)) {
                if (path.empty()) { return refuse("expected a comma-separated list of non-empty library paths"); }
                for (const char c : path) {
                    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) { return refuse("control characters in a library path"); }
                }
            }
            return std::string(text);
        }
        case field::auto_order: {
            for (const auto& w : split_commas(text)) {
                if (!is_provider_word(w) || w == "auto") { return refuse("expected a comma-separated list of provider words (not auto)"); }
            }
            return std::string(text);
        }
        case field::provider:
        case field::baseline: break;
    }
    return refuse("not a value field");
}

// ---------------------------------------------------------------------------
// Merge

namespace {

/** @brief A source's precedence: lower wins. */
int tier_rank(source s) {
    switch (s) {
        case source::application: return 0;
        case source::env: return 1;
        case source::file: return 2;
        case source::consumer_default: return 3;
        default: return 4;
    }
}

/** @brief Whether a request targets this field, Surface, level and width. */
bool same_key(const request& a, field f, surface s, level lv, width w) {
    if (a.f != f) { return false; }
    if (!is_slot_field(f)) { return true; }
    if (a.surf != s || a.lv != lv) { return false; }
    return lv != level::specific || a.wid == w;
}

/** @brief Whether a request applies in a scope. */
bool matches(const request& r, field f, const scope& sc) {
    if (r.f != f) { return false; }
    if (!sc.is_slot) { return true; }
    if (r.surf != sc.surf) { return false; }
    switch (r.lv) {
        case level::specific: return r.wid == sc.wid;
        case level::widthless: return sc.default_width == sc.wid;
        case level::all: return true;
    }
    return false;
}

bool eligible(const request& r, const scope& sc) { return !sc.frozen || r.seq <= sc.frozen_seq || r.src == source::application; }

} // namespace

std::string describe_request(const request& r) {
    std::string d = to_string(r.src);
    if (!r.origin.empty()) {
        d += " (" + r.origin + ")";
    } else if (!r.caller.empty()) {
        d += " (" + r.caller.describe() + ")";
    }
    return d;
}

merge_result merge_field(const std::vector<request>& reqs, field f, const scope& sc) {
    merge_result res;
    for (const auto& r : reqs) {
        if (!matches(r, f, sc) || r.st != request::state::active || !eligible(r, sc)) { continue; }
        if (res.win == nullptr) {
            res.win = &r;
            continue;
        }
        const auto better = [](const request& a, const request& b) {
            if (tier_rank(a.src) != tier_rank(b.src)) { return tier_rank(a.src) < tier_rank(b.src); }
            if (a.lv != b.lv) { return static_cast<int>(a.lv) > static_cast<int>(b.lv); }
            return a.seq < b.seq;
        };
        if (better(r, *res.win)) { res.win = &r; }
    }
    for (const auto& r : reqs) {
        if (!matches(r, f, sc) || &r == res.win) { continue; }
        shadowed_request s;
        s.src = r.src;
        s.value = r.text;
        s.caller = r.caller;
        s.origin = r.origin;
        if (r.st == request::state::rejected) {
            s.why = shadowed_request::reason::rejected;
            s.detail = r.detail;
        } else if (r.st == request::state::conflict) {
            s.why = shadowed_request::reason::conflict;
            s.detail = r.detail;
        } else if (!eligible(r, sc)) {
            s.why = shadowed_request::reason::late;
            s.detail = "arrived after the configuration resolved";
        } else {
            s.why = shadowed_request::reason::lower_tier;
            s.detail = "outranked by " + describe_request(*res.win);
        }
        res.shadowed.push_back(std::move(s));
    }
    return res;
}

} // namespace detail

// ---------------------------------------------------------------------------
// State

namespace {

std::string default_library_dir() {
#ifdef BLASIUS_HAVE_DLADDR
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(&default_library_dir), &info) != 0 && info.dli_fname != nullptr) {
        const std::string p = info.dli_fname;
        // A relative name would be relative to the current directory, which
        // discovery never searches.
        if (p.empty() || p[0] != '/') { return {}; }
        return p.substr(0, p.rfind('/'));
    }
#endif
    return {};
}

/** @brief Read the config file from disk; false when it cannot be read. */
bool default_read_file(const std::string& path, std::string& out) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) { return false; }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > (1U << 20)) { return false; }
    std::ifstream in(path, std::ios::binary);
    if (!in) { return false; }
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

/** @brief Send a resolver log entry to the library log. */
void default_sink(const log_entry& m) {
    // NOLINTNEXTLINE(readability-avoid-nested-conditional-operator): one condition per arm, read as a table
    const LogLevel l = m.lv == log_level::error ? LogLevel::Error : m.lv == log_level::warning ? LogLevel::Warning : LogLevel::Info;
    blasius::log(l, {.event = m.event, .slot = m.slot}, m.text);
}

} // namespace

resolver::state::state(resolver_options o) : opt(std::move(o)) {
    if (!opt.getenv_fn) {
        opt.getenv_fn = [](const char* n) { return secure_env(n); };
    }
    if (!opt.read_file) { opt.read_file = default_read_file; }
    if (!opt.library_dir) { opt.library_dir = default_library_dir; }
    if (!opt.sink) { opt.sink = default_sink; }
}

namespace {

/** @brief Holds the mutex and the messages a call produced, and sends them after unlocking. */
struct call {
    resolver::state* s;
    std::unique_lock<std::mutex> lk;
    std::vector<detail::message> out;
    explicit call(resolver::state& st) : s(&st), lk(st.mu) {}
    call(const call&) = delete;
    call& operator=(const call&) = delete;
    call(call&&) = delete;
    call& operator=(call&&) = delete;
    ~call() {
        if (lk.owns_lock()) { lk.unlock(); }
        for (const auto& m : out) {
            try {
                s->opt.sink(m);
            } catch (...) { // NOLINT(bugprone-empty-catch): a sink must not take the caller down
            }
        }
    }
};

} // namespace

detail::scope resolver::state::process_scope() const {
    detail::scope sc;
    sc.is_slot = false;
    sc.frozen = proc_frozen;
    sc.frozen_seq = proc_seq;
    return sc;
}

width resolver::state::merged_default_width() const {
    const auto m = detail::merge_field(reqs, field::default_width, process_scope());
    return (m.win != nullptr && m.win->text == "ilp64") ? width::ilp64 : width::lp64;
}

detail::scope resolver::state::slot_scope(surface s, width w) const {
    const auto& ss = slots[static_cast<int>(s)][static_cast<int>(w)];
    detail::scope sc;
    sc.is_slot = true;
    sc.surf = s;
    sc.wid = w;
    sc.frozen = ss.frozen;
    sc.frozen_seq = ss.seq;
    sc.default_width = ss.frozen ? ss.default_width : merged_default_width();
    return sc;
}

void resolver::state::freeze_process(std::vector<detail::message>& out) {
    if (proc_frozen) { return; }
    // Log what lost, once, as the fields settle.
    (void)build_process(true, out);
    proc_frozen = true;
    proc_seq = seq;
}

void resolver::state::freeze_slot(surface s, width w, std::vector<detail::message>& out) {
    freeze_process(out);
    auto& ss = slots[static_cast<int>(s)][static_cast<int>(w)];
    if (ss.frozen) { return; }
    (void)build_slot(s, w, true, out);
    ss.frozen = true;
    ss.seq = seq;
    ss.default_width = merged_default_width();
}

outcome resolver::state::add(tier t, field f, surface s, detail::level lv, width w, std::string canon, const caller_info& who,
                             std::vector<detail::message>& out) {
    using detail::level;
    // Which scopes does this request cover, and has any resolved?
    bool any_frozen = false;
    std::vector<std::pair<surface, width>> covered;
    if (detail::is_slot_field(f)) {
        if (lv == level::specific) {
            covered.emplace_back(s, w);
        } else if (lv == level::widthless) {
            covered.emplace_back(s, merged_default_width());
        } else {
            covered.emplace_back(s, width::lp64);
            covered.emplace_back(s, width::ilp64);
        }
        for (const auto& c : covered) {
            any_frozen = any_frozen || slots[static_cast<int>(c.first)][static_cast<int>(c.second)].frozen;
        }
    } else {
        any_frozen = proc_frozen;
    }

    detail::request r;
    r.src = t == tier::application ? source::application : source::consumer_default;
    r.f = f;
    r.surf = s;
    r.lv = lv;
    r.wid = w;
    r.text = canon;
    r.caller = who;

    if (t == tier::application) {
        std::erase_if(reqs, [&](const detail::request& e) {
            return e.src == source::application && e.st == detail::request::state::active && detail::same_key(e, f, s, lv, w);
        });
        r.seq = ++seq;
        reqs.push_back(std::move(r));
        return {.code = status::ok, .post_resolution = any_frozen};
    }

    const std::string key = detail::is_slot_field(f) ? detail::key_name(f, s, lv, w) : std::string(to_string(f));
    const std::string env = detail::env_name_of(key);
    const detail::request* first = nullptr;
    for (const auto& e : reqs) {
        if (e.src == source::consumer_default && e.st == detail::request::state::active && detail::same_key(e, f, s, lv, w)) {
            first = &e;
            break;
        }
    }
    const auto who_text = [](const caller_info& c) { return c.empty() ? std::string("an unknown caller") : c.describe(); };
    // The Slot a log record names: the one the key targets, both widths for an `all` key, none for a process-wide field.
    blasius_slot record_slot = BLASIUS_SLOT_NONE;
    if (detail::is_slot_field(f)) {
        const slot sl = lv == level::all ? make_all_slot(s) : make_slot(s, covered.front().second);
        record_slot = static_cast<blasius_slot>(static_cast<int>(sl));
    }

    // A request repeated verbatim is recorded once, so a caller that asks in a loop does not grow the log.
    const auto seen_before = [&](detail::request::state st) {
        return std::ranges::any_of(reqs, [&](const detail::request& e) {
            return e.src == r.src && e.st == st && e.text == canon && e.caller == who && detail::same_key(e, f, s, lv, w);
        });
    };

    if (!any_frozen && first != nullptr && first->text != canon) {
        if (seen_before(detail::request::state::conflict)) { return {.code = status::shadowed, .post_resolution = false}; }
        r.seq = ++seq;
        r.st = detail::request::state::conflict;
        r.detail = "the Consumer default from " + who_text(first->caller) + " ('" + first->text + "') came first";
        out.push_back({
            .lv = log_level::warning,
            .text = "conflicting Consumer defaults for " + key + ": " + who_text(first->caller) + " set '" + first->text + "' and " +
                who_text(who) + " set '" + canon + "'; keeping the first. Settle it with " + env + " or the config file.",
            .event = BLASIUS_LOG_EVENT_CONSUMER_DEFAULT_CONFLICT,
            .slot = record_slot,
        });
        reqs.push_back(std::move(r));
        return {.code = any_frozen ? status::already_resolved : status::shadowed, .post_resolution = false};
    }
    if (any_frozen && seen_before(detail::request::state::active)) { return {.code = status::already_resolved, .post_resolution = false}; }
    if (first == nullptr || any_frozen) {
        r.seq = ++seq;
        reqs.push_back(r);
    }
    if (!any_frozen) { return {.code = status::ok, .post_resolution = false}; }

    // Late: recorded, never applied to a resolved configuration.
    bool differs = false;
    std::string active;
    if (detail::is_slot_field(f)) {
        for (const auto& c : covered) {
            if (!slots[static_cast<int>(c.first)][static_cast<int>(c.second)].frozen) { continue; }
            std::vector<detail::message> scratch;
            const std::string now = detail::slot_field_text(build_slot(c.first, c.second, false, scratch), f);
            if (now != canon) {
                differs = true;
                active = now;
            }
        }
    } else {
        std::vector<detail::message> scratch;
        active = detail::process_field_text(build_process(false, scratch), f);
        differs = active != canon;
    }
    const std::string msg =
        "Consumer default " + key + " = '" + canon + "' from " + who_text(who) + " arrived after the configuration resolved and is ignored";
    if (differs) {
        out.push_back({
            .lv = log_level::warning,
            .text = msg + " (active: '" + active + "'). Set Consumer defaults at import, before any BLAS call.",
            .event = BLASIUS_LOG_EVENT_CONFIG_IGNORED,
            .slot = record_slot,
        });
    } else {
        out.push_back({
            .lv = log_level::info,
            .text = msg + "; it matches the active value.",
            .event = BLASIUS_LOG_EVENT_CONFIG_IGNORED,
            .slot = record_slot,
        });
    }
    return {.code = status::already_resolved, .post_resolution = false};
}

outcome resolver::state::add_provider(field f, tier t, slot sl, const provider_spec& spec, const caller_info& who,
                                      std::vector<detail::message>& out) {
    const detail::level lv = is_all(sl) ? detail::level::all : detail::level::specific;
    auto canon = detail::check_spec(spec, f == field::baseline, lv, opt.lib_key_ok);
    if (!canon) { return {.code = canon.error().code, .post_resolution = false}; }
    return add(t, f, surface_of(sl), lv, width_of(sl), std::move(*canon), who, out);
}

outcome resolver::state::add_other(tier t, field f, std::string_view text, const caller_info& who, std::vector<detail::message>& out) {
    auto canon = detail::canon_other(f, text);
    if (!canon) { return {.code = canon.error().code, .post_resolution = false}; }
    return add(t, f, surface::dense, detail::level::specific, width::lp64, std::move(*canon), who, out);
}

outcome resolver::state::add_text(tier t, std::string_view key, std::string_view value, const caller_info& who,
                                  std::vector<detail::message>& out) {
    const detail::key_def* kd = detail::find_key(key);
    if (kd == nullptr) { return {.code = status::unknown_key, .post_resolution = false}; }
    auto canon = (kd->f == field::provider || kd->f == field::baseline)
        ? detail::canon_provider_text(value, kd->f == field::baseline, kd->lv, opt.lib_key_ok)
        : detail::canon_other(kd->f, value);
    if (!canon) { return {.code = canon.error().code, .post_resolution = false}; }
    return add(t, kd->f, kd->surf, kd->lv, kd->wid, std::move(*canon), who, out);
}

// ---------------------------------------------------------------------------
// resolver

resolver::resolver(resolver_options opts) : st_(std::make_unique<state>(std::move(opts))) {}
resolver::~resolver() = default;

outcome resolver::provider(tier t, slot s, const provider_spec& spec, const caller_info& who) {
    call c(*st_);
    return st_->add_provider(field::provider, t, s, spec, who, c.out);
}

outcome resolver::baseline(tier t, slot s, const provider_spec& spec, const caller_info& who) {
    call c(*st_);
    return st_->add_provider(field::baseline, t, s, spec, who, c.out);
}

outcome resolver::auto_order(tier t, slot s, std::span<const std::string_view> order, const caller_info& who) {
    std::string text;
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (!detail::is_provider_word(order[i]) || order[i] == "auto") { return {.code = status::bad_value, .post_resolution = false}; }
        if (i != 0) { text += ','; }
        text += order[i];
    }
    auto canon = detail::canon_other(field::auto_order, text);
    if (!canon) { return {.code = status::bad_value, .post_resolution = false}; }
    call c(*st_);
    return st_->add(t, field::auto_order, surface_of(s), is_all(s) ? detail::level::all : detail::level::specific, width_of(s),
                    std::move(*canon), who, c.out);
}

outcome resolver::threads(tier t, std::int64_t n, const caller_info& who) {
    if (n < 0) { return {.code = status::bad_value, .post_resolution = false}; }
    call c(*st_);
    return st_->add_other(t, field::threads, std::to_string(n), who, c.out);
}

outcome resolver::on_missing(tier t, blasius::config::on_missing v, const caller_info& who) {
    call c(*st_);
    return st_->add_other(t, field::on_missing, v == blasius::config::on_missing::abort ? "abort" : "baseline", who, c.out);
}

outcome resolver::sparse_on_missing(tier t, blasius::config::sparse_on_missing v, const caller_info& who) {
    call c(*st_);
    return st_->add_other(t, field::sparse_on_missing, to_string(v), who, c.out);
}

outcome resolver::fortran_unserved(tier t, blasius::config::fortran_unserved v, const caller_info& who) {
    call c(*st_);
    return st_->add_other(t, field::fortran_unserved, to_string(v), who, c.out);
}

outcome resolver::nancheck(tier t, blasius::config::nancheck v, const caller_info& who) {
    call c(*st_);
    return st_->add_other(t, field::nancheck, v == blasius::config::nancheck::on ? "on" : "off", who, c.out);
}

outcome resolver::row_major(tier t, blasius::config::row_major v, const caller_info& who) {
    call c(*st_);
    return st_->add_other(t, field::row_major, v == blasius::config::row_major::fast ? "fast" : "exact", who, c.out);
}

outcome resolver::load(tier t, load_mode v, const caller_info& who) {
    call c(*st_);
    return st_->add_other(t, field::load, v == load_mode::eager ? "eager" : "lazy", who, c.out);
}

outcome resolver::log(tier t, std::string_view v, const caller_info& who) {
    call c(*st_);
    return st_->add_other(t, field::log, v, who, c.out);
}

outcome resolver::preload(tier t, unsigned flags, const caller_info& who) {
    std::string text;
    if ((flags & preload_named) != 0) { text += "named"; }
    if ((flags & preload_global) != 0) { text += text.empty() ? "global" : ",global"; }
    if (text.empty()) { text = "none"; }
    call c(*st_);
    return st_->add_other(t, field::preload, text, who, c.out);
}

outcome resolver::adapter_pin_libs(tier t, std::span<const std::string_view> paths, const caller_info& who) {
    std::string text;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        if (paths[i].empty() || paths[i].find(',') != std::string_view::npos) {
            return {.code = status::bad_value, .post_resolution = false};
        }
        if (i != 0) { text += ','; }
        text += paths[i];
    }
    if (!detail::canon_other(field::adapter_pin_libs, text)) { return {.code = status::bad_value, .post_resolution = false}; }
    call c(*st_);
    return st_->add_other(t, field::adapter_pin_libs, text, who, c.out);
}

outcome resolver::default_width(tier t, width v, const caller_info& who) {
    call c(*st_);
    return st_->add_other(t, field::default_width, to_string(v), who, c.out);
}

outcome resolver::apply_text(tier t, std::string_view key, std::string_view value, const caller_info& who) {
    call c(*st_);
    return st_->add_text(t, key, value, who, c.out);
}

expected<void, status> resolver::set_config_file(std::string_view path, const caller_info& who) {
    call c(*st_);
    if (st_->loaded) {
        st_->notes.push_back("config file '" + std::string(path) + "' from " + (who.empty() ? "an unknown caller" : who.describe()) +
                             " ignored: set after first use");
        return unexpected(status::already_resolved);
    }
    st_->inj = detail::injected{.is_file = true, .value = std::string(path), .who = who};
    return {};
}

expected<void, status> resolver::set_config_text(std::string_view text, const caller_info& who) {
    call c(*st_);
    if (st_->loaded) {
        st_->notes.push_back("config text from " + (who.empty() ? std::string("an unknown caller") : who.describe()) +
                             " ignored: set after first use");
        return unexpected(status::already_resolved);
    }
    st_->inj = detail::injected{.is_file = false, .value = std::string(text), .who = who};
    return {};
}

void resolver::load_sources() {
    call c(*st_);
    st_->load_locked(c.out);
}

bool resolver::sources_loaded() const {
    const std::scoped_lock lk(st_->mu);
    return st_->loaded;
}

bool resolver::is_resolved(surface s, width w) const {
    const std::scoped_lock lk(st_->mu);
    return st_->slots[static_cast<int>(s)][static_cast<int>(w)].frozen;
}

slot_config resolver::resolve(surface s, width w) {
    call c(*st_);
    st_->load_locked(c.out);
    st_->freeze_slot(s, w, c.out);
    std::vector<detail::message> none;
    return st_->build_slot(s, w, false, none);
}

process_config resolver::resolve_process() {
    call c(*st_);
    st_->load_locked(c.out);
    st_->freeze_process(c.out);
    std::vector<detail::message> none;
    return st_->build_process(false, none);
}

slot_config resolver::view(surface s, width w) {
    call c(*st_);
    st_->load_locked(c.out);
    std::vector<detail::message> none;
    return st_->build_slot(s, w, false, none);
}

process_config resolver::process_view() {
    call c(*st_);
    st_->load_locked(c.out);
    std::vector<detail::message> none;
    return st_->build_process(false, none);
}

/** @brief The process's resolver; never destroyed. */
resolver& process_resolver() {
    static resolver r{};
    return r;
}

} // namespace blasius::config
