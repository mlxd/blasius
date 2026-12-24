// SPDX-License-Identifier: Apache-2.0
/**
 * @file resolver.hpp
 * @brief Configuration resolver: every source merged into one configuration
 *        per Slot plus the process-wide fields, with provenance.
 *
 * See ADR 0004. Sources, highest first:
 *
 *     1. Application override   (code, tier::application)
 *     2. environment            (BLASIUS_*)
 *     3. config file            (blasius.toml; an injected file or text
 *                                keeps this rank)
 *     4. Consumer default       (code, tier::consumer_default)
 *     5. Default search, or `auto` (the built-in default)
 *
 * Provider identity (name, path or lib, mangling, binding, lapacke,
 * omp, threading) is taken whole from the highest source that states
 * any of it, for each of the `provider` and `baseline` fields. Every
 * other field merges per field. Within one source the most specific key
 * wins: `dense.lp64` beats the width-less `dense`, which beats
 * `dense.all`.
 *
 * This is library code over the spec and blasius.toml parsers and the
 * generated presets. Nothing here loads a provider or touches dispatch:
 * the caller of resolve() decides what to do with the answer.
 *
 * Thread safety: one resolver serialises every call on an internal
 * mutex, so any call may run on any thread. Log messages are emitted
 * after the mutex is released, so a sink may call back in.
 */
#ifndef BLASIUS_CONFIG_RESOLVER_HPP
#define BLASIUS_CONFIG_RESOLVER_HPP

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "blasius/blasius_config.h"
#include "provider_presets.hpp"
#include "provider_spec.hpp"

namespace blasius::config {

/** @brief A family of routines that dispatch together. */
enum class surface : std::uint8_t { dense, sparse };

/** @brief Index width. */
enum class width : std::uint8_t { lp64, ilp64 };

/** @brief What a request targets: a Surface and width, or `all` widths of a Surface. */
enum class slot : std::uint8_t { dense_lp64, dense_ilp64, dense_all, sparse_lp64, sparse_ilp64, sparse_all };

/** @brief The Surface a slot names. */
[[nodiscard]] constexpr surface surface_of(slot s) noexcept { return static_cast<int>(s) < 3 ? surface::dense : surface::sparse; }
/** @brief Whether a slot is an `_all` value (both widths) rather than one Slot. */
[[nodiscard]] constexpr bool is_all(slot s) noexcept { return static_cast<int>(s) % 3 == 2; }
/**
 * @brief The width a non-`all` slot names.
 *
 * Meaningless for an `all` slot.
 */
[[nodiscard]] constexpr width width_of(slot s) noexcept { return static_cast<int>(s) % 3 == 1 ? width::ilp64 : width::lp64; }
/** @brief The Slot of a Surface and width. */
[[nodiscard]] constexpr slot make_slot(surface s, width w) noexcept {
    return static_cast<slot>((static_cast<int>(s) * 3) + (w == width::ilp64 ? 1 : 0));
}
/** @brief The `_all` value of a Surface (both widths; not itself a Slot). */
[[nodiscard]] constexpr slot make_all_slot(surface s) noexcept { return static_cast<slot>((static_cast<int>(s) * 3) + 2); }

/** @brief Which of the two programmatic tiers a code request is made at. */
enum class tier : std::uint8_t { application, consumer_default };

/** @brief Where a resolved field's value came from. */
enum class source : std::uint8_t { application, env, file, consumer_default, default_search, auto_ };

/**
 * @brief The configuration fields.
 *
 * The first three are per Slot, the rest process-wide.
 */
enum class field : std::uint8_t {
    provider = 0,
    baseline = 1,
    auto_order = 2,
    threads = 3,
    on_missing = 4,
    nancheck = 5,
    row_major = 6,
    load = 7,
    log = 8,
    preload = 9,
    default_width = 10,
    /** Value 12, as in the C ABI: 11 is the C-only `log_sink`. */
    adapter_pin_libs = 12,
    sparse_on_missing = 13,
    fortran_unserved = 14,
};

enum class on_missing : std::uint8_t { baseline, abort };
/** @brief `sparse.on_missing`: the `on_missing` choices for sparse, and `status`, which only sparse can return. */
enum class sparse_on_missing : std::uint8_t { baseline, abort, status };
/** @brief `fortran.unserved`: whether an Unserved Fortran routine reports through its INFO argument or aborts. */
enum class fortran_unserved : std::uint8_t { info, abort };
enum class nancheck : std::uint8_t { on, off };
enum class row_major : std::uint8_t { exact, fast };
enum class load_mode : std::uint8_t { lazy, eager };

/** @brief `preload` flag bits. */
inline constexpr unsigned preload_named = 1U;  /**< the `named` source */
inline constexpr unsigned preload_global = 2U; /**< the `global` source */

/**
 * @name Names for logs and provenance
 * The lower-case word each value has in config text and logs.
 * @{
 */
[[nodiscard]] const char* to_string(surface /*s*/) noexcept;
[[nodiscard]] const char* to_string(width /*w*/) noexcept;
[[nodiscard]] const char* to_string(source /*s*/) noexcept;
[[nodiscard]] const char* to_string(field /*f*/) noexcept;
[[nodiscard]] const char* to_string(sparse_on_missing /*v*/) noexcept;
[[nodiscard]] const char* to_string(fortran_unserved /*v*/) noexcept;
/** @} */

/** @brief The object a programmatic request came from. */
struct caller_info {
    std::string object; /**< shared object or executable (dladdr), or a Python module name */
    std::string file;   /**< the Python source file, when the caller passes one */

    friend bool operator==(const caller_info&, const caller_info&) = default;
    /** @brief Whether the caller is unknown. */
    [[nodiscard]] bool empty() const noexcept { return object.empty() && file.empty(); }
    /** @brief "object" or "object (file)"; empty when unknown. */
    [[nodiscard]] std::string describe() const;
};

/**
 * @brief dladdr on a return address.
 *
 * The C layer passes __builtin_return_address(0). An address that dladdr can not place gives an
 * empty caller.
 */
[[nodiscard]] caller_info caller_from_address(const void* address);

/** @brief Level of a message sent to the sink. */
enum class log_level : std::uint8_t { error = 1, warning = 2, info = 3 };

/**
 * @brief One message: its level and text, and what it is about (the record fields of
 *        blasius_log_record that the resolver knows).
 */
struct log_entry {
    log_level lv = log_level::info;
    std::string text;
    blasius_log_event event = BLASIUS_LOG_EVENT_OTHER;
    blasius_slot slot = BLASIUS_SLOT_NONE;
};

/** @brief Where the resolver sends its log entries (tests capture them). */
using log_sink = std::function<void(const log_entry&)>;

/**
 * @brief The environment reader the library uses by default: secure_getenv (macOS: nothing when
 *        issetugid()), so a setuid or setgid process ignores BLASius env.
 */
// NOLINTNEXTLINE(readability-redundant-declaration): logging.hpp repeats it to avoid including this header
[[nodiscard]] const char* secure_env(const char* name) noexcept;

/** @brief Cpu vendor, for the compiled-in `auto` order. */
enum class cpu_vendor : std::uint8_t { other, intel, amd };

/**
 * @brief The `-DBLASIUS_AUTO_ORDER=<words>` value this build was configured with, as
 *        comma-separated provider words: nullopt when it was not set (the table holds, as in every
 *        published build), empty when it was set empty.
 */
[[nodiscard]] std::optional<std::string_view> build_auto_order() noexcept;

/** @brief The `-DBLASIUS_CONFIG_DIR=<directory>` this build was configured with; nullopt when it was not set. */
[[nodiscard]] std::optional<std::string_view> build_config_dir() noexcept;

/**
 * @brief The compiled-in Best-available search order (ADR 0007) for a Surface: Linux x86_64 Intel
 *        `mkl`, AMD `aocl,mkl`, other none; Linux aarch64 `armpl`; macOS arm64 `accelerate`.
 *
 * A `build` order (build_auto_order()) replaces the row of this build's own platform, whatever the
 * cpu vendor. Dense only; empty where the platform has no entry.
 */
[[nodiscard]] std::vector<std::string_view> default_auto_order(surface s, std::optional<presets::Platform> platform, cpu_vendor vendor,
                                                               std::optional<std::string_view> build = build_auto_order());

/**
 * @brief Everything that makes the resolver depend on the process.
 *
 * A default-constructed value reads the real environment and files; tests replace pieces.
 */
struct resolver_options {
    /**
     * @brief Environment reader.
     *
     * Called for each BLASIUS_* name the resolver knows, once, at first use. Default: secure_env.
     */
    std::function<const char*(const char*)> getenv_fn;
    /**
     * @brief File reader: true and the contents in `out` on success.
     *
     * Default: reads a regular file of at most 1 MiB.
     */
    std::function<bool(const std::string& path, std::string& out)> read_file;
    /**
     * @brief The directory of libblasius, for discovery step 2.
     *
     * Empty means unknown and skips the step. Default: dladdr on this library (a relative result is
     * dropped: discovery never searches the current directory).
     */
    std::function<std::string()> library_dir;
    /**
     * @brief Where messages go.
     *
     * Default: blasius::log from utils/logging.hpp.
     */
    log_sink sink;
    /**
     * @brief The platform presets are taken from.
     *
     * Default: this build's. Nullopt means "none": words get no preset.
     */
    std::optional<presets::Platform> platform = default_platform();
    /**
     * @brief The cpu vendor for the `auto` order.
     *
     * Default: cpuid on x86_64, else other.
     */
    cpu_vendor vendor = detect_cpu_vendor();
    /**
     * @brief The build's `-DBLASIUS_AUTO_ORDER` (see default_auto_order()).
     *
     * Default: this build's; tests replace it.
     */
    std::optional<std::string_view> build_auto_order = config::build_auto_order();
    /**
     * @brief The build's `-DBLASIUS_CONFIG_DIR`: discovery step 2 looks here, and not beside the library.
     *
     * Default: this build's; tests replace it.
     */
    std::optional<std::string_view> build_config_dir = config::build_config_dir();
    /**
     * @brief Whether `lib=` is accepted.
     *
     * Default: the spec parser's (Linux only).
     */
    bool lib_key_ok = lib_key_supported;

    /** @brief This build's platform, for the preset table; none on an unknown one. */
    [[nodiscard]] static std::optional<presets::Platform> default_platform() noexcept;
    /** @brief This machine's CPU vendor (CPUID on x86), for the `auto` order. */
    [[nodiscard]] static cpu_vendor detect_cpu_vendor() noexcept;
};

/** @brief A provider identity with owned strings. */
class owned_spec {
  public:
    /** @brief An empty identity (nothing stated). */
    owned_spec() = default;
    ~owned_spec() = default;
    owned_spec(const owned_spec& o) { *this = o; }
    /** @brief Copy, re-pointing the views at this object's own strings. */
    owned_spec& operator=(const owned_spec& o);
    owned_spec(owned_spec&&) noexcept = default;
    owned_spec& operator=(owned_spec&&) noexcept = default;

    /** @brief Copy the strings `s` points at. */
    explicit owned_spec(const provider_spec& s) { assign(s); }

    /** @brief Replace this identity with a copy of `s`'s. */
    void assign(const provider_spec& s);

    /** @brief Parse spec text: the identity, or the status saying why not. */
    [[nodiscard]] static expected<owned_spec, status> parse(std::string_view text);

    /**
     * @brief A view of the strings.
     *
     * Valid while this object is alive and unchanged.
     */
    [[nodiscard]] provider_spec view() const noexcept;
    /** @brief Spec text, or empty when nothing is stated or it cannot be formatted. */
    [[nodiscard]] std::string to_string() const;
    [[nodiscard]] bool has_identity() const noexcept { return name || path || lib; }

    std::optional<std::string> name, path, lib, prefix, suffix, fortran_prefix, fortran_suffix;
    blasius::binding binding{};
    blasius::lapacke lapacke{};
    blasius::omp omp{};
    blasius::threading threading{};
    blasius::backend backend{};
    blasius::fortran_returns fortran_returns{};
    blasius::cblas cblas{};
};

/** @brief A request that did not win, and why. */
struct shadowed_request {
    enum class reason : std::uint8_t {
        lower_tier, /**< outranked by a higher source or a more specific key */
        conflict,   /**< a later Consumer default that differs from the first */
        late,       /**< arrived after the configuration resolved */
        rejected,   /**< a bad value or unusable identity in env or file; dropped */
    };
    source src = source::default_search;
    std::string value;
    caller_info caller;
    std::string origin;
    reason why = reason::lower_tier;
    std::string detail; /**< e.g. what it lost to, or why it was rejected */
};

[[nodiscard]] const char* to_string(shadowed_request::reason /*r*/) noexcept;

/** @brief Where a field's value came from. */
struct provenance {
    source src = source::default_search;
    caller_info caller; /**< for the programmatic tiers */
    std::string origin; /**< env var name, "file:line", "<injected>:line"; empty for code */
    std::vector<shadowed_request> shadowed;
};

/** @brief A resolved provider identity (the `provider` or `baseline` field). */
struct provider_choice {
    bool from_default_search = true;         /**< no source stated one */
    owned_spec stated;                       /**< as the winning source states it */
    owned_spec effective;                    /**< the stated identity with a word's preset filled in */
    std::optional<presets::Provider> preset; /**< the preset a word matched, if any */
    bool is_auto = false;                    /**< the word `auto` */
    /**
     * @brief The winning request names this one width (`dense.lp64.provider`,
     *        `BLASIUS_DENSE_ILP64_PROVIDER`, a code request on one width's Slot), not both (`all`)
     *        and not the width-less key.
     *
     * The `preload` source takes this as the width of a preloaded object no preset recognises.
     */
    bool width_stated = false;
    provenance prov;
};

/** @brief One Slot's configuration. */
struct slot_config {
    surface surf = surface::dense;
    width wid = width::lp64;
    bool resolved = false; /**< frozen: later Consumer defaults no longer apply */
    provider_choice provider;
    provider_choice baseline;
    std::vector<std::string> auto_order;
    provenance auto_order_prov;
};

/** @brief A resolved value and where it came from. */
template <class T>
struct valued {
    T value{}; /**< the value */
    provenance prov;
};

/** @brief The process-wide fields. */
struct process_config {
    bool resolved = false;
    valued<std::optional<std::int64_t>> threads;
    valued<blasius::config::on_missing> on_missing{};
    /** @brief `sparse.on_missing`; unset when no source sets it (see sparse_choice()). */
    valued<std::optional<blasius::config::sparse_on_missing>> sparse_on_missing;
    valued<blasius::config::fortran_unserved> fortran_unserved{};
    valued<std::optional<blasius::config::nancheck>> nancheck;
    valued<blasius::config::row_major> row_major{};
    valued<blasius::config::load_mode> load{};
    valued<std::optional<std::string>> log;
    /** @brief `named` when no source sets it. */
    valued<unsigned> preload{.value = preload_named, .prov = {}};
    valued<width> default_width{};
    /** @brief Runtime pin libraries, in order; empty when no source sets it. */
    valued<std::vector<std::string>> adapter_pin_libs;

    /** @brief What sparse does when a provider can't serve something: `sparse.on_missing`, else what `on_missing` says. */
    [[nodiscard]] blasius::config::sparse_on_missing sparse_choice() const noexcept;
};

/** @brief One field's resolved value, as text, and where it came from. */
struct field_report {
    std::string value;
    provenance prov;
};

/** @brief Result of a configuration request. */
struct [[nodiscard]] outcome {
    status code = status::ok;
    /**
     * @brief An Application override arrived after its configuration resolved.
     *
     * For `provider` that is a Swap; the caller performs it. Any other field applies from now on.
     */
    bool post_resolution = false;
};

/**
 * @brief Decides each field's value from the four configuration sources (ADR 0004).
 *
 * Records every request with its tier, source and caller, reads the environment and the
 * config file once, and freezes a Slot's configuration at its first use. A field's value is
 * the highest-precedence request: Application override, environment, config file, Consumer
 * default, then Default search; a Provider spec is taken whole from one source. Every
 * request that lost stays listed for blasius_explain().
 *
 * Thread-safe: one mutex guards the state; log entries are sent after it is released.
 */
class resolver {
  public:
    /** @brief A resolver reading the sources `opts` names (the real environment and file by default). */
    explicit resolver(resolver_options opts = {});
    /** @brief Release the state. */
    ~resolver();
    resolver(const resolver&) = delete;
    resolver& operator=(const resolver&) = delete;
    resolver(resolver&&) = delete;
    resolver& operator=(resolver&&) = delete;

    /**
     * @name Requests
     * Application override or Consumer default, chosen by `t`. Requests never
     * read the environment or the config file.
     * Consumer default statuses: ok; shadowed (differs from an earlier
     * default, which wins); already_resolved (the Slot or process-wide
     * fields had resolved; the request is recorded as late); incomplete_identity,
     * bad_value for invalid input. An Application override applies at once.
     * @{
     */
    outcome provider(tier t, slot s, const provider_spec& spec, const caller_info& who = {});
    outcome baseline(tier t, slot s, const provider_spec& spec, const caller_info& who = {});
    /** @brief `order` holds provider words. */
    outcome auto_order(tier t, slot s, std::span<const std::string_view> order, const caller_info& who = {});
    outcome threads(tier t, std::int64_t n, const caller_info& who = {});
    outcome on_missing(tier t, blasius::config::on_missing v, const caller_info& who = {});
    /** @brief `sparse.on_missing`: `on_missing` for sparse alone, whichever source set that. */
    outcome sparse_on_missing(tier t, blasius::config::sparse_on_missing v, const caller_info& who = {});
    /** @brief `fortran.unserved`: what an Unserved Fortran routine that has an INFO argument does. */
    outcome fortran_unserved(tier t, blasius::config::fortran_unserved v, const caller_info& who = {});
    outcome nancheck(tier t, blasius::config::nancheck v, const caller_info& who = {});
    outcome row_major(tier t, blasius::config::row_major v, const caller_info& who = {});
    outcome load(tier t, load_mode v, const caller_info& who = {});
    outcome log(tier t, std::string_view v, const caller_info& who = {});
    outcome preload(tier t, unsigned flags, const caller_info& who = {});
    /** @brief `adapter_pin_libs`: runtime pin library paths, in order; empty clears. */
    outcome adapter_pin_libs(tier t, std::span<const std::string_view> paths, const caller_info& who = {});
    outcome default_width(tier t, width v, const caller_info& who = {});
    /**
     * @brief The same, keyed by the file's dotted key and text value ("dense.lp64.provider",
     *        "mkl"). unknown_key for a key that names no field.
     */
    outcome apply_text(tier t, std::string_view key, std::string_view value, const caller_info& who = {});
    /**
     * @}
     */

    /**
     * @brief Application-only: inject a config file or its text at file rank, in place of
     *        discovery.
     *
     * Error already_resolved after first use.
     */
    [[nodiscard]] expected<void, status> set_config_file(std::string_view path, const caller_info& who = {});
    [[nodiscard]] expected<void, status> set_config_text(std::string_view text, const caller_info& who = {});

    /**
     * @brief Read the environment and the config file now, if not yet read.
     *
     * Every call below does this itself; call it to make first use explicit.
     */
    void load_sources();
    /** @brief Whether the environment and the config file have been read. */
    [[nodiscard]] bool sources_loaded() const;

    /**
     * @brief First use of a Slot: freeze its configuration.
     *
     * Later Consumer defaults for it return already_resolved. Also freezes the process-wide fields.
     */
    [[nodiscard]] slot_config resolve(surface s, width w);
    /**
     * @brief Freeze the process-wide fields only (an eager load of a field that is not tied to a
     *        Slot).
     */
    [[nodiscard]] process_config resolve_process();
    /** @brief The current answer without freezing (reads sources on first use). */
    [[nodiscard]] slot_config view(surface s, width w);
    [[nodiscard]] process_config process_view();
    [[nodiscard]] bool is_resolved(surface s, width w) const;

    /**
     * @brief What `spec` would resolve to as the `provider` or `baseline` field (`f`) of Slot `s`
     *        at width `w`, without recording anything: validated as a request for `s` would be,
     *        then a word's preset filled in for `w`.
     *
     * The error is the status a request would return for invalid input (bad_value,
     * incomplete_identity, ...). Used to Swap before a post-resolution Application override is
     * recorded, so a Swap that fails leaves the configuration as it was.
     */
    [[nodiscard]] expected<provider_choice, status> preview(field f, slot s, width w, const provider_spec& spec) const;

    /**
     * @brief Provenance of every field, as text.
     *
     * Deterministic.
     */
    [[nodiscard]] std::string explain();

    /**
     * @brief `name` read through this resolver's environment reader (secure_env by default), at the
     *        time of the call.
     *
     * Provider discovery reads the vendor variables (MKLROOT, ...) through it, so a setuid process
     * ignores them and a test's fake environment covers them too.
     */
    [[nodiscard]] const char* env(const char* name) const;

    /**
     * @brief One field of Slot `s`/`w` (ignored for a process-wide field): its value as the text
     *        explain() prints, and its provenance.
     *
     * Reads the sources on first use; never freezes anything.
     */
    [[nodiscard]] field_report report(field f, surface s, width w);

    /** @brief Internal state; defined in resolver_impl.hpp. */
    struct state;

  private:
    std::unique_ptr<state> st_;
};

/** @brief The process's resolver: default options, created on first use. */
[[nodiscard]] resolver& process_resolver();

} // namespace blasius::config

#endif // BLASIUS_CONFIG_RESOLVER_HPP
