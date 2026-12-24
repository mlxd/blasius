// SPDX-License-Identifier: Apache-2.0
/**
 * @file blasius.hpp
 * @brief The header-only C++20 wrapper over the BLASius C ABI.
 *
 * libblasius exports C only, so that a Consumer built with any compiler, C++
 * standard library or language can share the one library in a process
 * (ADR 0005, `docs/adr/0005-c-only-abi-with-header-only-cpp-wrapper.md`).
 * This header is the recommended API where host tooling is already C++: it
 * turns status codes and caller buffers into `blasius::expected`, owned
 * strings and vectors. It calls only the exported C functions and nothing
 * internal, and everything here is inline, so a Consumer links only
 * `BLASius::blasius`.
 *
 * It mirrors the C layer name for name in `namespace blasius`: drop the
 * `blasius_` prefix; enumerators drop `BLASIUS_<TYPE>_` and are lower case;
 * a C++ keyword gets a trailing underscore (`auto_`). The C headers hold the
 * full contract of each call; the blocks here say what the wrapper adds.
 *
 *     blasius_set_provider(BLASIUS_DENSE_LP64, &spec)
 *     blasius::set_provider(blasius::dense_lp64, {.name = "mkl"})
 *
 * Shape:
 * - A call that can fail returns `blasius::expected<T, blasius::status>`. A
 *   call whose only result is a status returns `expected<status, status>`:
 *   the statuses that are not failures (`ok`, `shadowed`,
 *   `swapped_with_bypass`) are the value, every other status is `error()`, so
 *   `if (!r)` means a real failure. The sparse calls return
 *   `expected<T or void, sparse_status>`, a value exactly on
 *   `sparse_status::ok`.
 * - Where the C call fills a caller buffer and reports the size needed, the
 *   wrapper owns the retry and returns owned data (`std::string`,
 *   `std::vector`). A C string that may be NULL becomes a
 *   `std::optional<std::string>`.
 * - Inputs are `std::string_view` and `std::span`. A string holding a NUL
 *   byte cannot reach the C layer intact and is `status::bad_value`.
 * - No exceptions are thrown, and everything compiles and runs under
 *   `-fno-exceptions`. Allocation failure is the standard library's (with
 *   `-fno-exceptions`, it aborts).
 * - The enums are the C API's own C++ definitions (`blasius::abi`, the C
 *   headers are generated from them), brought into
 *   `blasius` with using-declarations, so values pass to the C entry points
 *   without a cast.
 * - Every other name is declared in the inline namespace of the `blasius::expected`
 *   the translation unit selected (`blasius::std_expected` or
 *   `blasius::own_expected`, blasius_expected.hpp). Two translation units
 *   built with different standards then name different functions and types,
 *   and cannot silently mix two layouts of one `expected` through the
 *   one-definition rule.
 *
 * It also declares the 64-bit pointer overloads of ADR 0002: every ILP64
 * CBLAS or LAPACKE spelling that takes an index-integer pointer gets an
 * overload of the same name that accepts either signed 64-bit pointer
 * spelling (`long*` and `long long*`, const as the C prototype is) and
 * forwards it without a copy, so C++ callers never cast. See the end of this
 * header.
 *
 * Include it instead of blasius.h; the blasius.h switches (`BLASIUS_PREFIXED`,
 * `BLASIUS_COMPAT`, `BLASIUS_ILP64`, `BLASIUS_INT64`) apply and are defined
 * before the include. C++20 or later.
 *
 * @code
 * #include <blasius/blasius.hpp>
 *
 * if (auto r = blasius::set_provider(blasius::dense_all, {.name = "openblas"}); !r) {
 *     std::println("no OpenBLAS: {}", blasius::status_string(r.error()));
 * }
 * if (auto info = blasius::get_slot_info(blasius::dense_lp64); info && info->active) {
 *     std::println("dense LP64 runs on {}", info->provider_name.value_or("?"));
 * }
 * @endcode
 */
#ifndef BLASIUS_HPP
#define BLASIUS_HPP

#if (defined(_MSVC_LANG) ? _MSVC_LANG : __cplusplus) < 202002L
#error "blasius.hpp needs C++20 or later; C callers include blasius.h"
#endif

#include <array>
#include <complex>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "blasius.h"
#include "blasius_expected.hpp"
#include "blasius_sparse.h"

// The API reference (docs/Doxyfile defines BLASIUS_DOXYGEN) shows the names as
// callers write them, blasius::name, without the inline namespace.
#ifdef BLASIUS_DOXYGEN
namespace blasius {
#elif BLASIUS_HAS_STD_EXPECTED
namespace blasius::inline std_expected {
#else
namespace blasius::inline own_expected {
#endif
// One check is off for the whole wrapper. readability-redundant-member-init:
// the `{}` on aggregate members is what lets a Consumer's designated
// initializer omit them without -Wmissing-field-initializers
// (-Wmissing-designated-field-initializers in clang) under -Wextra.
// The enums the wrapper uses are the abi ones, whose `int` base is
// kept, and suppressed, in include/blasius/abi/.
// NOLINTBEGIN(readability-redundant-member-init): see above

/*
 * The enums are the C API's own C++ definitions (include/blasius/abi/): the
 * wrapper takes them as they are, so a value passes between it and the C entry points without a
 * cast. The using-declarations sit in the inline namespace like every
 * other wrapper name, so `blasius::std_expected::status` still names the type.
 */
using abi::backend;
using abi::binding;
using abi::cblas;
using abi::field;
using abi::fortran_returns;
using abi::fortran_unserved;
using abi::lapack_info_kind;
using abi::lapacke;
using abi::load;
using abi::log_event;
using abi::log_level;
using abi::nancheck;
using abi::omp;
using abi::on_missing;
using abi::preload;
using abi::route;
using abi::row_major;
using abi::shadow_reason;
using abi::slot;
using abi::source;
using abi::sparse_desc;
using abi::sparse_diag;
using abi::sparse_dtype;
using abi::sparse_fill;
using abi::sparse_format;
using abi::sparse_hint;
using abi::sparse_kind;
using abi::sparse_layout;
using abi::sparse_on_missing;
using abi::sparse_op;
using abi::sparse_status;
using abi::sparse_task;
using abi::status;
using abi::thread_control;
using abi::threading;
using abi::width;

// ============================================================== statuses ====

/**
 * @brief A short, static, lower-case name for a status (blasius_status_string()).
 * @param s The status.
 * @return "ok", "already_resolved", ...; "unknown" for a value this library
 *         does not know.
 */
[[nodiscard]] inline std::string_view status_string(status s) noexcept { return blasius_status_string(s); }

/**
 * @brief Whether a LAPACKE `info` lies in the band BLASius reserves (blasius_lapack_info_is_blasius()).
 * @param info A LAPACKE return value at either width.
 * @return true for any value in the band, assigned or not; false for every netlib or provider code.
 */
[[nodiscard]] inline bool lapack_info_is_blasius(std::int64_t info) noexcept { return blasius_lapack_info_is_blasius(info) != 0; }

/**
 * @brief The status a band `info` stands for (blasius_lapack_info_status()): status::unserved for
 *        BLASIUS_LAPACK_INFO_UNSERVED, status::ok outside the band.
 * @param info A LAPACKE return value at either width.
 * @return status::unserved, status::internal_error for a band value this version does not assign,
 *         or status::ok for a value outside the band (the routine's own `info`).
 */
[[nodiscard]] inline status lapack_info_status(std::int64_t info) noexcept { return blasius_lapack_info_status(info); }

/**
 * @brief A LAPACKE call that ran: the value of lapack_info_result().
 * @tparam I The caller's `info` type (`lapack_int` at either width), kept so nothing narrows.
 */
template <std::signed_integral I>
struct lapack_ran {
    lapack_info_kind kind; /**< lapack_info_kind::ok, or lapack_info_kind::numerical when `info > 0`. */
    I info;                /**< The raw `info`: 0, or the routine-specific index of a numerical issue. */
};

/**
 * @brief A LAPACKE call that failed, so its outputs are not meaningful: the error of
 *        lapack_info_result().
 * @tparam I The caller's `info` type (`lapack_int` at either width), kept so nothing narrows.
 */
template <std::signed_integral I>
struct lapack_failure {
    lapack_info_kind kind; /**< illegal_argument, out_of_memory, unserved or unknown_blasius. */
    I info;                /**< The raw `info`: `-i` for argument `i`, `-1010` or `-1011`, or a band value. */
};

/**
 * @brief Decode a LAPACKE `info` (blasius_lapack_info_classify()).
 *
 * Wrap any raw call: `if (!r)` means the call failed, as for every other `expected` this wrapper
 * returns, and a value whose `kind` is lapack_info_kind::numerical means it ran
 * but the maths or the input data has an issue, so a positive `info` never reads as plain success.
 * The classification is the C library's, so the band has one source of truth; that is why this
 * is not `constexpr`. Throws nothing.
 *
 * @code
 * auto r = blasius::lapack_info_result(LAPACKE_dgesv(LAPACK_COL_MAJOR, n, nrhs, a, lda, ipiv, b, ldb));
 * if (!r) { return r.error(); }  // failed: the outputs are not meaningful
 * if (r->kind == blasius::lapack_info_kind::numerical) { singular_at(r->info); }  // ran, but U(info,info) is 0
 * @endcode
 *
 * @tparam I The type of `info`, deduced: an LP64 `lapack_int` comes back as `int`, an ILP64 one as
 *           a 64-bit integer.
 * @param info A LAPACKE return value.
 * @return lapack_ran (kind `ok` or `numerical`), or the error lapack_failure (any other kind).
 */
template <std::signed_integral I>
[[nodiscard]] inline expected<lapack_ran<I>, lapack_failure<I>> lapack_info_result(I info) noexcept {
    const auto kind = blasius_lapack_info_classify(static_cast<std::int64_t>(info));
    if (kind == lapack_info_kind::ok || kind == lapack_info_kind::numerical) { return lapack_ran<I>{.kind = kind, .info = info}; }
    return unexpected(lapack_failure<I>{.kind = kind, .info = info});
}

// ========================================================= slots, widths ====

using enum slot;

// ======================================================== provider spec ====

/**
 * @brief One provider identity (::blasius_provider_spec): a Provider spec.
 *
 * Every field is optional and
 * default-initialised to `std::nullopt`, which means not stated (the C struct's
 * NULL or UNSET). A stated empty string is `""`: `.prefix = ""` states the
 * empty prefix. The strings are views: whatever they point at must outlive the
 * spec. It may grow at any 0.N minor.
 *
 *   blasius::provider_spec mkl{.name = "mkl", .threading = blasius::threading::serial};
 */
struct provider_spec {
    std::optional<std::string_view> name{};                      /**< a provider word, or "auto" */
    std::optional<std::string_view> path{};                      /**< contains '/'; opened as given */
    std::optional<std::string_view> lib{};                       /**< leaf name for the loader's search */
    std::optional<std::string_view> prefix{};                    /**< Symbol mangling prefix. */
    std::optional<std::string_view> suffix{};                    /**< Symbol mangling suffix. */
    std::optional<std::string_view> fortran_prefix{};            /**< Fortran Symbol mangling prefix. */
    std::optional<std::string_view> fortran_suffix{};            /**< Fortran Symbol mangling suffix. */
    std::optional<::blasius::binding> binding{};                 /**< Binding mode. */
    std::optional<::blasius::lapacke> lapacke{};                 /**< Where LAPACKE comes from. */
    std::optional<::blasius::omp> omp{};                         /**< OpenMP runtime family. */
    std::optional<::blasius::threading> threading{};             /**< Threading variant. */
    std::optional<::blasius::backend> backend{};                 /**< Backend; reserved. */
    std::optional<::blasius::fortran_returns> fortran_returns{}; /**< Fortran return convention. */
    std::optional<::blasius::cblas> cblas{};                     /**< Where CBLAS comes from. */

    /**
     * @brief Parse spec text (blasius_provider_spec_parse()).
     * @param text    The spec text.
     * @param storage Where the result's strings land; must outlive the
     *                result. `text.size() + 1` bytes are always enough.
     * @return The spec, or the parse status as the error
     *         (`status::buffer_too_small` if `storage` is too small,
     *         `status::bad_value` for a NUL in `text`).
     */
    [[nodiscard]] static expected<provider_spec, status> parse(std::string_view text, std::span<char> storage);

    /**
     * @brief The spec as text (blasius_provider_spec_format()), escaping commas.
     * @return The text, or why the spec cannot be written as text.
     */
    [[nodiscard]] expected<std::string, status> to_string() const;
};

// ============================================================ provenance ====

/** @brief The object a programmatic request came from. */
struct caller {
    std::optional<std::string> object{}; /**< The calling shared object or executable, or a Python module name. */
    std::optional<std::string> file{};   /**< The calling Python source file; empty for C and C++ callers. */
};

/** @brief A request that lost. */
struct shadowed {
    ::blasius::source source = ::blasius::source::application; /**< The tier the request came from. */
    std::optional<std::string> value{};                        /**< The requested value, as text. */
    ::blasius::caller caller{};                                /**< Who made it, for the programmatic tiers. */
    std::optional<std::string> origin{};                       /**< Env var name, "file:line" or "<injected>:line"; empty for code. */
    ::blasius::shadow_reason reason = ::blasius::shadow_reason::lower_tier; /**< Why it lost. */
    std::optional<std::string> detail{};                                    /**< What it lost to, or why it was rejected. */
};

/** @brief Where one field's value came from. */
struct provenance {
    std::optional<std::string> value{};                           /**< The resolved value, as text. */
    ::blasius::source source = ::blasius::source::default_search; /**< The tier that won. */
    ::blasius::caller caller{};                                   /**< Who set it, for the programmatic tiers. */
    std::optional<std::string> origin{};                          /**< Env var name, "file:line" or "<injected>:line"; empty for code. */
    std::vector<::blasius::shadowed> shadowed{};                  /**< Requests that lost, oldest first. */
};

// ==================================================== run-time results ====

/** @brief What a provider does with the requested thread count (::blasius_thread_control_kind). */
using control_kind = abi::thread_control_kind;

/** @brief What provider isolation did when the Active provider was first prepared. */
struct isolation_report {
    bool primed = false;          /**< Whether the prime hook ran. */
    bool rebound = false;         /**< Whether rebinding ran (Linux ELF only). */
    bool initialised = false;     /**< Whether the init hook ran. */
    std::uint64_t prepare_ns = 0; /**< The whole first prepare, in nanoseconds. */
};

/** @brief One Slot, as get_slot_info() reports it (::blasius_slot_info). */
struct slot_info {
    bool active = false;                         /**< Whether the Slot has an Active provider. */
    std::optional<std::string> provider_name{};  /**< The library file name, registered name, or sparse provider word. */
    std::optional<std::string> library_path{};   /**< As configured; empty for a built-in provider. */
    std::optional<std::string> prefix{};         /**< "" is the empty prefix; empty optional for sparse. */
    std::optional<std::string> suffix{};         /**< "" is the empty suffix; empty optional for sparse. */
    std::optional<::blasius::binding> binding{}; /**< Empty for sparse and with no Active provider. */
    ::blasius::thread_control thread_control = ::blasius::thread_control::unknown; /**< Detected at first prepare. */
    ::blasius::control_kind control_kind = ::blasius::control_kind::none;          /**< What the provider does with the requested count. */
    std::optional<std::string>
        serving_runtime{};                       /**< The OpenMP runtime object serving the provider; empty when it is not OpenMP-served. */
    std::optional<::blasius::backend> backend{}; /**< Empty with no Active provider. */
    std::uint64_t swap_count = 0;                /**< Publishes so far, including the first. */
    ::blasius::status last_failure_status = ::blasius::status::ok; /**< The most recent failed Swap's status; `ok` if none. */
    std::optional<std::string> last_failure{};                     /**< Why it failed ("step: status: detail"). */
    ::blasius::isolation_report isolation{};                       /**< The Active provider's first prepare; dense only. */
};

/** @brief Which provider serves one routine, and by which route. */
struct routine_route {
    std::optional<std::string> routine{};                /**< The canonical spec name. */
    ::blasius::route route = ::blasius::route::unserved; /**< How it is reached. */
    std::optional<std::string> provider{};               /**< The serving provider's library path; empty when Unserved. */
};

/** @brief The Active provider's coverage of a dense Slot. */
struct coverage {
    std::optional<std::string> active_provider{};   /**< The Active provider's library path. */
    std::optional<std::string> baseline_provider{}; /**< The Baseline provider's library path, when one was needed and opened. */
    std::size_t routine_count = 0;                  /**< Dispatched routines. */
    std::size_t native_count = 0;                   /**< Of those, exported by the Active provider. */
    std::size_t adapter_count = 0;                  /**< Of those, served through an Adapter. */
    std::vector<routine_route> gaps{};              /**< Every other routine, in index order. */
};

/**
 * @brief One Consumer whose standard names at a dense Slot's width bind straight to another object,
 *        so those calls never reach BLASius (blasius_bypass).
 */
struct bypass {
    std::string consumer{};   /**< The Consumer's path. */
    std::string object{};     /**< The object those names bind to. */
    std::size_t routines = 0; /**< How many routines of this width bind there. */
};

/** @brief One Slot's outcome of load_all. */
struct slot_status {
    ::blasius::slot slot = ::blasius::slot::dense_lp64; /**< The Slot. */
    ::blasius::status status = ::blasius::status::ok;   /**< `ok`, or why it has no Active and Baseline provider open. */
};

/**
 * @brief What this libblasius was built with, and the run-time state those build facts bound
 *        (blasius_build_info).
 */
struct build_info {
    bool lapacke_adapter = false; /**< Whether the LAPACKE Adapter is built in. */
    int adapter_pin_slots = 0;    /**< Compiled-in pinned Adapter entry slots per width; 0 without the Adapter. */
    /**
     * @brief Slots assigned so far, per width: index with `static_cast<std::size_t>(width::lp64)`,
     *        or use pin_slots_used().
     */
    std::array<int, 2> adapter_pin_slots_used{};
    int adapter_pin_cap = 0; /**< Slots per width at run time, at most: 64; 0 without the Adapter. */

    /**
     * @brief The pinned Adapter entry slots assigned so far at one width.
     * @param w The width.
     * @return `adapter_pin_slots_used` at `w`.
     */
    [[nodiscard]] int pin_slots_used(width w) const noexcept { return adapter_pin_slots_used[static_cast<std::size_t>(w)]; }
};

/**
 * @brief A looked-up entry point: a generic function pointer, used as the
 *        routine's own type through `as<Sig>()`.
 *
 * It is pinned to the provider it was looked up in, does not follow a later
 * Swap, and stays valid for the process lifetime (providers are never
 * unloaded).
 */
class symbol {
  public:
    /** @brief The generic function pointer type the C lookups return. */
    using pointer = void (*)();

    /** @brief No entry point. */
    constexpr symbol() noexcept = default;
    /**
     * @brief Wrap a looked-up pointer.
     * @param p The entry point.
     */
    constexpr explicit symbol(pointer p) noexcept : p_(p) {}

    /**
     * @brief The entry point, untyped.
     * @return The pointer; null for a default-constructed symbol.
     */
    [[nodiscard]] constexpr pointer get() const noexcept { return p_; }

    /**
     * @brief The entry point as the routine's own type.
     * @tparam Sig The routine's function type, e.g.
     *             `double(int, const double*, int, const double*, int)`.
     * @return The pointer, cast to `Sig*`.
     */
    template <class Sig>
    [[nodiscard]] Sig* as() const noexcept
        requires std::is_function_v<Sig>
    {
        return reinterpret_cast<Sig*>(p_);
    }

  private:
    pointer p_ = nullptr;
};

// ========================================================== the details ====

namespace wrapper_detail {

/**
 * Whether a status is a success of a status-only call: `ok`,
 * `shadowed` (recorded; an earlier Consumer default holds the field) and
 * `swapped_with_bypass` (the Swap published) are; every other status, and any
 * value this header does not know, is a failure. The one place the split is
 * made; the Python module uses the same one. Every
 * enumerator is listed, so a new one has to be classified here.
 */
[[nodiscard]] constexpr bool is_success(status s) noexcept {
    switch (s) {
        case status::ok:
        case status::shadowed:
        case status::swapped_with_bypass: return true;
        case status::incomplete_identity:
        case status::unknown_key:
        case status::bad_value:
        case status::buffer_too_small:
        case status::already_resolved:
        case status::library_not_found:
        case status::symbol_not_found:
        case status::no_provider:
        case status::unsupported:
        case status::provider_failure:
        case status::isolation_failed:
        case status::refused_same_names_both_widths:
        case status::refused_openmp_family:
        case status::internal_error:
        case status::unserved: return false;
    }
    return false;
}

/**
 * @brief A status-only C result: the status as the value when it is a success, else as the error.
 */
[[nodiscard]] inline expected<status, status> result(blasius_status st) {
    const auto s = st;
    if (is_success(s)) { return s; }
    return unexpected(s);
}

/**
 * @brief Copy a C string that may be NULL out of a caller buffer.
 * @param s The string, or NULL.
 * @return An owned copy; empty for NULL.
 */
[[nodiscard]] inline std::optional<std::string> owned(const char* s) {
    if (s == nullptr) { return std::nullopt; }
    return std::string(s);
}

/**
 * @brief View a static C string that may be NULL.
 * @param s The string, or NULL.
 * @return A view; empty for NULL.
 */
[[nodiscard]] inline std::string_view view(const char* s) noexcept { return s == nullptr ? std::string_view{} : std::string_view(s); }

/**
 * @brief Whether a view holds a NUL byte, which a C string cannot carry.
 * @param s The view.
 * @return Whether it does.
 */
[[nodiscard]] constexpr bool has_nul(std::string_view s) noexcept { return s.find('\0') != std::string_view::npos; }

/** @brief A NUL-terminated copy of a view, for a C call. */
class c_str {
  public:
    /**
     * @brief Copy `s`, NUL-terminated.
     * @param s The view.
     */
    explicit c_str(std::string_view s) : s_(s), ok_(!has_nul(s)) {}
    c_str(const c_str&) = delete;
    c_str& operator=(const c_str&) = delete;
    c_str(c_str&&) = delete;
    c_str& operator=(c_str&&) = delete;
    ~c_str() = default;

    /** @brief Whether the copy is the whole view (it held no NUL). */
    [[nodiscard]] bool ok() const noexcept { return ok_; }
    /** @brief The C string; valid while this object lives. */
    [[nodiscard]] const char* get() const noexcept { return s_.c_str(); }

  private:
    std::string s_;
    bool ok_;
};

/**
 * @brief A provider_spec as the C struct, with NUL-terminated copies of its stated strings.
 *
 * Pinned in place: the struct points into its own buffer.
 */
class c_spec {
  public:
    /**
     * @brief Copy every stated string of `s` into one buffer and point the C
     *        struct at the copies.
     * @param s The spec.
     */
    explicit c_spec(const provider_spec& s) {
        const std::optional<std::string_view>* in[] = {
            &s.name, &s.path, &s.lib, &s.prefix, &s.suffix, &s.fortran_prefix, &s.fortran_suffix,
        };
        std::size_t at[std::size(in)] = {};
        for (std::size_t i = 0; i < std::size(in); ++i) {
            const std::optional<std::string_view>& v = *in[i];
            if (!v) { continue; }
            if (has_nul(*v)) { ok_ = false; }
            at[i] = buf_.size();
            buf_.append(*v);
            buf_.push_back('\0');
        }
        const char* out[std::size(in)] = {};
        for (std::size_t i = 0; i < std::size(in); ++i) {
            out[i] = in[i]->has_value() ? buf_.data() + at[i] : nullptr;
        }
        c_.name = out[0];
        c_.path = out[1];
        c_.lib = out[2];
        c_.prefix = out[3];
        c_.suffix = out[4];
        c_.fortran_prefix = out[5];
        c_.fortran_suffix = out[6];
        c_.binding = s.binding ? *s.binding : BLASIUS_BINDING_UNSET;
        c_.lapacke = s.lapacke ? *s.lapacke : BLASIUS_LAPACKE_UNSET;
        c_.omp = s.omp ? *s.omp : BLASIUS_OMP_UNSET;
        c_.threading = s.threading ? *s.threading : BLASIUS_THREADING_UNSET;
        c_.backend = s.backend ? *s.backend : BLASIUS_BACKEND_UNSET;
        c_.fortran_returns = s.fortran_returns ? *s.fortran_returns : BLASIUS_FORTRAN_RETURNS_UNSET;
        c_.cblas = s.cblas ? *s.cblas : BLASIUS_CBLAS_UNSET;
    }
    c_spec(const c_spec&) = delete;
    c_spec& operator=(const c_spec&) = delete;
    c_spec(c_spec&&) = delete;
    c_spec& operator=(c_spec&&) = delete;
    ~c_spec() = default;

    /** @brief Whether every string reached the C struct intact (none held a NUL). */
    [[nodiscard]] bool ok() const noexcept { return ok_; }
    /** @brief The C struct; valid while this object lives. */
    [[nodiscard]] const blasius_provider_spec* get() const noexcept { return &c_; }

  private:
    std::string buf_;
    blasius_provider_spec c_{};
    bool ok_ = true;
};

/** @brief A C string as an optional view: NULL is not stated. */
[[nodiscard]] inline std::optional<std::string_view> opt_view(const char* s) noexcept {
    if (s == nullptr) { return std::nullopt; }
    return std::string_view(s);
}

/** @brief A C spec enum as an optional C++ one: 0 (UNSET) is not stated. */
template <class E, class C>
[[nodiscard]] constexpr std::optional<E> opt_enum(C c) noexcept {
    if (static_cast<int>(c) == 0) { return std::nullopt; }
    return static_cast<E>(c);
}

/**
 * @brief A C provider spec as the C++ one; its views point at the C strings.
 * @param c The C spec.
 * @return The spec.
 */
[[nodiscard]] inline provider_spec from_c(const blasius_provider_spec& c) noexcept {
    provider_spec s;
    s.name = opt_view(c.name);
    s.path = opt_view(c.path);
    s.lib = opt_view(c.lib);
    s.prefix = opt_view(c.prefix);
    s.suffix = opt_view(c.suffix);
    s.fortran_prefix = opt_view(c.fortran_prefix);
    s.fortran_suffix = opt_view(c.fortran_suffix);
    s.binding = opt_enum<binding>(c.binding);
    s.lapacke = opt_enum<lapacke>(c.lapacke);
    s.omp = opt_enum<omp>(c.omp);
    s.threading = opt_enum<threading>(c.threading);
    s.backend = opt_enum<backend>(c.backend);
    s.fortran_returns = opt_enum<fortran_returns>(c.fortran_returns);
    s.cblas = opt_enum<cblas>(c.cblas);
    return s;
}

/**
 * @brief The C buffer protocol: call `fill(buf, cap, &needed)` and, while it says
 *        BLASIUS_STATUS_BUFFER_TOO_SMALL, grow the buffer to `needed` and call again.
 *
 * A result that keeps changing size between calls (a racing Swap or configuration change) gives up
 * after a few tries with buffer_too_small.
 */
template <class Fill>
[[nodiscard]] blasius_status with_buffer(std::vector<unsigned char>& buf, Fill&& fill) {
    if (buf.empty()) { buf.resize(512); }
    for (int attempt = 0; attempt < 8; ++attempt) {
        std::size_t needed = 0;
        const blasius_status st = fill(static_cast<void*>(buf.data()), buf.size(), &needed);
        if (st != BLASIUS_STATUS_BUFFER_TOO_SMALL || needed <= buf.size()) { return st; }
        buf.resize(needed);
    }
    return BLASIUS_STATUS_BUFFER_TOO_SMALL;
}

/**
 * @brief A C caller as an owned C++ one.
 * @param c The C caller.
 * @return The copy.
 */
[[nodiscard]] inline caller from_c(const blasius_caller& c) { return {.object = owned(c.object), .file = owned(c.file)}; }

/**
 * @brief A C routine route as an owned C++ one.
 * @param r The C route.
 * @return The copy.
 */
[[nodiscard]] inline routine_route from_c(const blasius_routine_route& r) {
    return {.routine = owned(r.routine), .route = r.route, .provider = owned(r.provider)};
}

/**
 * @brief An owning copy of a C Bypass report's entries.
 * @param r The C report.
 * @return The Bypasses.
 */
[[nodiscard]] inline std::vector<bypass> from_c(const blasius_bypass_report& r) {
    std::vector<bypass> out;
    out.reserve(r.n_bypasses);
    for (std::size_t i = 0; i < r.n_bypasses; ++i) {
        out.push_back({.consumer = r.bypasses[i].consumer, .object = r.bypasses[i].object, .routines = r.bypasses[i].routines});
    }
    return out;
}

/**
 * @brief A C lookup's result as an `expected<symbol, status>`.
 * @param st The C status.
 * @param fn The pointer the lookup stored.
 * @return The symbol on ::BLASIUS_STATUS_OK, else the status as the error.
 */
[[nodiscard]] inline expected<symbol, status> found(blasius_status st, void (*fn)()) {
    if (st != BLASIUS_STATUS_OK) { return unexpected(st); }
    return symbol(fn);
}

} // namespace wrapper_detail

// ===================================================== provider spec text ====

inline expected<provider_spec, status> provider_spec::parse(std::string_view text, std::span<char> storage) {
    const wrapper_detail::c_str t(text);
    if (!t.ok()) { return unexpected(status::bad_value); }
    blasius_provider_spec out{};
    const blasius_status st = blasius_provider_spec_parse(t.get(), &out, storage.data(), storage.size(), nullptr);
    if (st != BLASIUS_STATUS_OK) { return unexpected(st); }
    return wrapper_detail::from_c(out);
}

inline expected<std::string, status> provider_spec::to_string() const {
    const wrapper_detail::c_spec c(*this);
    if (!c.ok()) { return unexpected(status::bad_value); }
    std::string text(64, '\0');
    for (int attempt = 0; attempt < 4; ++attempt) {
        std::size_t needed = 0;
        const blasius_status st = blasius_provider_spec_format(c.get(), text.data(), text.size() + 1, &needed);
        if (st == BLASIUS_STATUS_OK) {
            text.resize(needed - 1);
            return text;
        }
        if (st != BLASIUS_STATUS_BUFFER_TOO_SMALL || needed == 0) { return unexpected(st); }
        text.assign(needed - 1, '\0');
    }
    return unexpected(status::buffer_too_small);
}

// ========================================== configuration, both tiers ====
//
// set_<field> is the Application override, default_<field> the Consumer
// default (blasius_config.h has the rules). Each returns
// expected<status, status>: the value is `ok`, `shadowed` (recorded, but an
// earlier Consumer default holds the field) or `swapped_with_bypass` (the Swap
// published); `error()` is any other status (wrapper_detail::is_success).

/**
 * @brief Application override of a Slot's provider; a Swap once the Slot has
 *        resolved (blasius_set_provider()).
 * @param s    A Slot, or `*_all` for both widths.
 * @param spec The provider; copied.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_provider(slot s, const provider_spec& spec) {
    const wrapper_detail::c_spec c(spec);
    if (!c.ok()) { return unexpected(status::bad_value); }
    return wrapper_detail::result(blasius_set_provider(s, c.get()));
}
/**
 * @brief Consumer default for a Slot's provider (blasius_default_provider()).
 * @param s    A Slot, or `*_all`.
 * @param spec The preferred provider; copied.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> default_provider(slot s, const provider_spec& spec) {
    const wrapper_detail::c_spec c(spec);
    if (!c.ok()) { return unexpected(status::bad_value); }
    return wrapper_detail::result(blasius_default_provider(s, c.get()));
}

/**
 * @brief Application override of a Slot's Baseline provider (blasius_set_baseline()).
 * @param s    A Slot, or `*_all`.
 * @param spec The Baseline provider (not `auto`); copied.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_baseline(slot s, const provider_spec& spec) {
    const wrapper_detail::c_spec c(spec);
    if (!c.ok()) { return unexpected(status::bad_value); }
    return wrapper_detail::result(blasius_set_baseline(s, c.get()));
}
/**
 * @brief Consumer default for a Slot's Baseline provider (blasius_default_baseline()).
 * @param s    A Slot, or `*_all`.
 * @param spec The Baseline provider (not `auto`); copied.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> default_baseline(slot s, const provider_spec& spec) {
    const wrapper_detail::c_spec c(spec);
    if (!c.ok()) { return unexpected(status::bad_value); }
    return wrapper_detail::result(blasius_default_baseline(s, c.get()));
}

namespace wrapper_detail {

/**
 * @brief Call a C words setter with NUL-terminated copies of `words`.
 * @tparam Call `blasius_status(const char* const*, std::size_t)`.
 * @param words The words; one holding a NUL is `status::bad_value`.
 * @param call  The C setter.
 * @return As result().
 */
template <class Call>
[[nodiscard]] expected<status, status> with_words(std::span<const std::string_view> words, Call&& call) {
    std::vector<std::string> owned_words{};
    std::vector<const char*> ptrs{};
    owned_words.reserve(words.size());
    ptrs.reserve(words.size());
    for (const std::string_view w : words) {
        if (has_nul(w)) { return unexpected(status::bad_value); }
        owned_words.emplace_back(w);
    }
    for (const std::string& w : owned_words) {
        ptrs.push_back(w.c_str());
    }
    return result(call(ptrs.empty() ? nullptr : ptrs.data(), ptrs.size()));
}

/**
 * @brief Call a C text setter with a NUL-terminated copy of `text`.
 * @tparam Call `blasius_status(const char*)`.
 * @param text The text; one holding a NUL is `status::bad_value`.
 * @param call The C setter.
 * @return As result().
 */
template <class Call>
[[nodiscard]] expected<status, status> with_text(std::string_view text, Call&& call) {
    const c_str t(text);
    if (!t.ok()) { return unexpected(status::bad_value); }
    return result(call(t.get()));
}

} // namespace wrapper_detail

/**
 * @brief Application override of a Slot's Best-available search order (blasius_set_auto_order()).
 * @param s     A Slot, or `*_all`.
 * @param words Provider words (not `auto`); copied.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_auto_order(slot s, std::span<const std::string_view> words) {
    return wrapper_detail::with_words(words, [s](const char* const* w, std::size_t n) { return blasius_set_auto_order(s, w, n); });
}
/**
 * @brief Consumer default for a Slot's Best-available search order.
 * @param s     A Slot, or `*_all`.
 * @param words Provider words (not `auto`); copied.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> default_auto_order(slot s, std::span<const std::string_view> words) {
    return wrapper_detail::with_words(words, [s](const char* const* w, std::size_t n) { return blasius_default_auto_order(s, w, n); });
}

/**
 * @brief Application override of the runtime pin libraries (blasius_set_adapter_pin_libs()).
 * @param paths Library paths, in the order they take slots; copied. Empty clears the field.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_adapter_pin_libs(std::span<const std::string_view> paths) {
    return wrapper_detail::with_words(paths, [](const char* const* w, std::size_t n) { return blasius_set_adapter_pin_libs(w, n); });
}
/**
 * @brief Consumer default for the runtime pin libraries.
 * @param paths Library paths, in the order they take slots; copied.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> default_adapter_pin_libs(std::span<const std::string_view> paths) {
    return wrapper_detail::with_words(paths, [](const char* const* w, std::size_t n) { return blasius_default_adapter_pin_libs(w, n); });
}

/**
 * @brief Application override of the requested thread count (blasius_set_threads()).
 * @param n 0 or more; 0 means the physical cores in the CPU affinity mask.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_threads(int n) { return wrapper_detail::result(blasius_set_threads(n)); }
/**
 * @brief Consumer default for the requested thread count.
 * @param n 0 or more; 0 means the physical cores in the CPU affinity mask.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> default_threads(int n) { return wrapper_detail::result(blasius_default_threads(n)); }

/**
 * @brief Application override of what a call to a Gap does (blasius_set_on_missing()).
 * @param v The value.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_on_missing(on_missing v) { return wrapper_detail::result(blasius_set_on_missing(v)); }
/**
 * @brief Consumer default of what a call to a Gap does (blasius_default_on_missing()).
 * @param v The value.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> default_on_missing(on_missing v) {
    return wrapper_detail::result(blasius_default_on_missing(v));
}
/**
 * @brief Application override of what sparse does when a provider can't serve something
 *        (blasius_set_sparse_on_missing()); it wins over `on_missing`.
 * @param v The behaviour.
 * @return A set's result.
 */
[[nodiscard]] inline expected<status, status> set_sparse_on_missing(sparse_on_missing v) {
    return wrapper_detail::result(blasius_set_sparse_on_missing(v));
}
/**
 * @brief Consumer default of what sparse does when a provider can't serve something
 *        (blasius_default_sparse_on_missing()).
 * @param v The behaviour.
 * @return A default's result.
 */
[[nodiscard]] inline expected<status, status> default_sparse_on_missing(sparse_on_missing v) {
    return wrapper_detail::result(blasius_default_sparse_on_missing(v));
}

/**
 * @brief Application override of what a Fortran LAPACK routine that nothing serves does
 *        (blasius_set_fortran_unserved()).
 * @param v The behaviour.
 * @return A set's result.
 */
[[nodiscard]] inline expected<status, status> set_fortran_unserved(fortran_unserved v) {
    return wrapper_detail::result(blasius_set_fortran_unserved(v));
}
/**
 * @brief Consumer default of what a Fortran LAPACK routine that nothing serves does
 *        (blasius_default_fortran_unserved()).
 * @param v The behaviour.
 * @return A default's result.
 */
[[nodiscard]] inline expected<status, status> default_fortran_unserved(fortran_unserved v) {
    return wrapper_detail::result(blasius_default_fortran_unserved(v));
}

/**
 * @brief Application override of LAPACKE's NaN check (blasius_set_nancheck()).
 * @param v The value.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_nancheck(nancheck v) { return wrapper_detail::result(blasius_set_nancheck(v)); }
/**
 * @brief Consumer default of LAPACKE's NaN check (blasius_default_nancheck()).
 * @param v The value.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> default_nancheck(nancheck v) { return wrapper_detail::result(blasius_default_nancheck(v)); }

/**
 * @brief Application override of how row-major LAPACKE is served (blasius_set_row_major()).
 * @param v The value.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_row_major(row_major v) { return wrapper_detail::result(blasius_set_row_major(v)); }
/**
 * @brief Consumer default of how row-major LAPACKE is served (blasius_default_row_major()).
 * @param v The value.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> default_row_major(row_major v) {
    return wrapper_detail::result(blasius_default_row_major(v));
}

/**
 * @brief Application override of when providers open (blasius_set_load()).
 * @param v The value.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_load(load v) { return wrapper_detail::result(blasius_set_load(v)); }
/**
 * @brief Consumer default of when providers open (blasius_default_load()).
 * @param v The value.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> default_load(load v) { return wrapper_detail::result(blasius_default_load(v)); }

/**
 * @brief Application override of the log level (blasius_set_log()).
 * @param level "error", "warning", "info" or "debug".
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_log(std::string_view level) {
    return wrapper_detail::with_text(level, [](const char* t) { return blasius_set_log(t); });
}
/**
 * @brief Consumer default for the log level.
 * @param level "error", "warning", "info" or "debug".
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> default_log(std::string_view level) {
    return wrapper_detail::with_text(level, [](const char* t) { return blasius_default_log(t); });
}

/**
 * @brief Application override of what the `preload` provider source means (blasius_set_preload()).
 * @param flags `preload::none`, or `preload::named` and/or `preload::global`.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_preload(preload flags) {
    return wrapper_detail::result(blasius_set_preload(static_cast<unsigned>(flags)));
}
/**
 * @brief Consumer default for what the `preload` provider source means.
 * @param flags `preload::none`, or `preload::named` and/or `preload::global`.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> default_preload(preload flags) {
    return wrapper_detail::result(blasius_default_preload(static_cast<unsigned>(flags)));
}

/**
 * @brief Use this config file in place of discovery; Application only, before
 *        first use (blasius_set_config_file()).
 * @param path The file.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_config_file(std::string_view path) {
    return wrapper_detail::with_text(path, [](const char* t) { return blasius_set_config_file(t); });
}
/**
 * @brief Use this config text in place of discovery; Application only, before
 *        first use (blasius_set_config_text()).
 * @param text TOML text.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_config_text(std::string_view text) {
    return wrapper_detail::with_text(text, [](const char* t) { return blasius_set_config_text(t); });
}

/**
 * @brief Where a field gets its value, and every request that lost to it
 *        (blasius_explain()).
 * @param f The field.
 * @param s One Slot for a per-Slot field; ignored for a process-wide one.
 * @return The provenance, owned; or the C call's status as the error.
 *
 * @code
 * if (auto p = blasius::explain(blasius::field::provider, blasius::dense_lp64)) {
 *     std::println("provider = {}", p->value.value_or("(none)"));
 * }
 * @endcode
 */
[[nodiscard]] inline expected<provenance, status> explain(field f, slot s) {
    std::vector<unsigned char> buf{};
    blasius_provenance p{};
    const blasius_status st = wrapper_detail::with_buffer(
        buf, [&](void* b, std::size_t cap, std::size_t* needed) { return blasius_explain(f, s, &p, b, cap, needed); });
    if (st != BLASIUS_STATUS_OK) { return unexpected(st); }
    provenance out;
    out.value = wrapper_detail::owned(p.value);
    out.source = p.source;
    out.caller = wrapper_detail::from_c(p.caller);
    out.origin = wrapper_detail::owned(p.origin);
    out.shadowed.reserve(p.n_shadowed);
    for (std::size_t i = 0; i < p.n_shadowed; ++i) {
        const blasius_shadowed& c = p.shadowed[i];
        out.shadowed.push_back({
            .source = c.source,
            .value = wrapper_detail::owned(c.value),
            .caller = wrapper_detail::from_c(c.caller),
            .origin = wrapper_detail::owned(c.origin),
            .reason = c.reason,
            .detail = wrapper_detail::owned(c.detail),
        });
    }
    return out;
}

// ============================================================== log sink ====

/**
 * @brief One log record, as a view: valid only for the call to the sink, so copy what you keep.
 *
 * An absent string is empty (`data()` null).
 */
struct log_record {
    ::blasius::log_level level = ::blasius::log_level::info;  /**< How severe. */
    ::blasius::log_event event = ::blasius::log_event::other; /**< What it is about. */
    std::optional<::blasius::slot> slot{};                    /**< Empty for a record about no Slot. */
    std::string_view routine{};                               /**< E.g. "dgetrf"; empty when none. */
    std::string_view provider{};                              /**< The provider it concerns; empty when none. */
    std::string_view baseline{};                              /**< The Baseline provider involved; empty when none. */
    std::string_view message{};                               /**< Without the "blasius[level]: " prefix. */
};

namespace wrapper_detail {

/** @brief A wrapper sink, type-erased. */
using log_callable = std::function<void(const log_record&)>;

/**
 * @brief The callables this translation unit's wrapper installed, one per tier.
 *
 * A set replaces the C pair first; the C call returns only when no delivery still uses the old
 * pair, so the old callable is freed after it.
 */
struct log_sinks {
    std::mutex mu;
    std::unique_ptr<log_callable> held[2];
};

/**
 * @brief The process's (this translation unit's) sink holder.
 * @return The holder; never destroyed, because a record may arrive during exit.
 */
inline log_sinks& sinks() {
    static auto* const s = new log_sinks; // never destroyed: a record may arrive during exit
    return *s;
}

/** @brief Depth of wrapper sinks running on this thread. */
inline thread_local int t_in_sink = 0;

/**
 * @brief The C sink every wrapper sink is installed through: converts the
 *        record and calls the held callable.
 * @param user The held ::log_callable.
 * @param rec  The C record.
 */
inline void log_trampoline(void* user, const blasius_log_record* rec) {
    log_record r;
    r.level = static_cast<log_level>(rec->level);
    r.event = static_cast<log_event>(rec->event);
    if (rec->slot != BLASIUS_SLOT_NONE) { r.slot = rec->slot; }
    r.routine = view(rec->routine);
    r.provider = view(rec->provider);
    r.baseline = view(rec->baseline);
    r.message = view(rec->message);
    struct depth {
        depth() noexcept { ++t_in_sink; }
        ~depth() { --t_in_sink; } // also when the callable throws (which it must not)
        depth(const depth&) = delete;
        depth& operator=(const depth&) = delete;
        depth(depth&&) = delete;
        depth& operator=(depth&&) = delete;
    } in_sink;
    (*static_cast<const log_callable*>(user))(r);
}

/**
 * @brief Install `fn` as a tier's sink, then free the callable it replaced.
 * @param tier 0 for the Application override, 1 for the Consumer default.
 * @param fn   The callable; empty clears the tier.
 * @return `ok`, or `unsupported` from inside a sink.
 */
inline expected<status, status> set_sink(int tier, log_callable fn) {
    // From inside a sink the C call cannot wait for the old callable's other
    // deliveries, so it could not be freed safely: refused.
    if (t_in_sink > 0) { return unexpected(status::unsupported); }
    auto& s = sinks();
    const std::scoped_lock lk(s.mu);
    std::unique_ptr<log_callable> next = fn ? std::make_unique<log_callable>(std::move(fn)) : nullptr;
    const blasius_log_fn c_fn = next != nullptr ? &log_trampoline : nullptr;
    const blasius_status st = tier == 0 ? blasius_set_log_sink(c_fn, next.get()) : blasius_default_log_sink(c_fn, next.get());
    if (st != BLASIUS_STATUS_OK) { return unexpected(st); }
    s.held[tier] = std::move(next); // the old callable: no delivery uses it any more
    return status::ok;
}

} // namespace wrapper_detail

/**
 * @brief Where log records go (blasius_set_log_sink / blasius_default_log_sink): an Application
 *        override beats a Consumer default; with neither, stderr.
 *
 * Live, also after the configuration resolved. `fn` is any callable taking `const log_record&`; it
 * may run on any thread, concurrently, with no BLASius lock held, and must not throw. An empty
 * callable or `nullptr` clears the tier. The wrapper keeps the callable until it is replaced; when
 * these return, the replaced one is destroyed and never called again.
 *
 * Not from inside a sink: that returns `status::unsupported` for a sink set
 * through this wrapper (a C sink must not call these either).
 *
 * @tparam F A callable taking `const log_record&`.
 * @param fn The sink.
 * @return `ok`, or the error.
 *
 * @code
 * (void)blasius::set_log_sink([](const blasius::log_record& r) {
 *     if (r.level == blasius::log_level::error) { std::println(stderr, "{}", r.message); }
 * });
 * @endcode
 */
template <class F>
    requires std::is_invocable_v<F&, const log_record&>
[[nodiscard]] inline expected<status, status> set_log_sink(F&& fn) {
    return wrapper_detail::set_sink(0, wrapper_detail::log_callable(std::forward<F>(fn)));
}
/**
 * @brief Clear the Application override of the log sink.
 * @return `ok`, or the error.
 */
[[nodiscard]] inline expected<status, status> set_log_sink(std::nullptr_t) { return wrapper_detail::set_sink(0, {}); }

/**
 * @brief Consumer default for where log records go; see set_log_sink().
 * @tparam F A callable taking `const log_record&`.
 * @param fn The sink.
 * @return `ok`, or the error.
 */
template <class F>
    requires std::is_invocable_v<F&, const log_record&>
[[nodiscard]] inline expected<status, status> default_log_sink(F&& fn) {
    return wrapper_detail::set_sink(1, wrapper_detail::log_callable(std::forward<F>(fn)));
}
/**
 * @brief Clear the Consumer default of the log sink.
 * @return `ok`, or the error.
 */
[[nodiscard]] inline expected<status, status> default_log_sink(std::nullptr_t) { return wrapper_detail::set_sink(1, {}); }

// ============================================================== run time ====

/**
 * @brief What a Slot is now: its Active provider, Swaps and last failure
 *        (blasius_get_slot_info()). Never resolves it.
 * @param s One Slot, not `*_all`.
 * @return The report, owned; or the C call's status as the error.
 */
[[nodiscard]] inline expected<slot_info, status> get_slot_info(slot s) {
    std::vector<unsigned char> buf{};
    blasius_slot_info c{};
    const blasius_status st = wrapper_detail::with_buffer(
        buf, [&](void* b, std::size_t cap, std::size_t* needed) { return blasius_get_slot_info(s, &c, b, cap, needed); });
    if (st != BLASIUS_STATUS_OK) { return unexpected(st); }
    slot_info out;
    out.active = c.active != 0;
    out.provider_name = wrapper_detail::owned(c.provider_name);
    out.library_path = wrapper_detail::owned(c.library_path);
    out.prefix = wrapper_detail::owned(c.prefix);
    out.suffix = wrapper_detail::owned(c.suffix);
    out.binding = wrapper_detail::opt_enum<binding>(c.binding);
    out.thread_control = c.thread_control;
    out.control_kind = c.control_kind;
    out.serving_runtime = wrapper_detail::owned(c.serving_runtime);
    out.backend = wrapper_detail::opt_enum<backend>(c.backend);
    out.swap_count = c.swap_count;
    out.last_failure_status = c.last_failure_status;
    out.last_failure = wrapper_detail::owned(c.last_failure);
    out.isolation = {
        .primed = c.isolation.primed != 0,
        .rebound = c.isolation.rebound != 0,
        .initialised = c.isolation.initialised != 0,
        .prepare_ns = c.isolation.prepare_ns,
    };
    return out;
}

/**
 * @brief Spec lookup: what dispatch would call now for a routine
 *        (blasius_lookup()). Resolves an empty Slot, as a call would.
 * @param routine A canonical spec name, e.g. "cblas_dgemm".
 * @param w       The width.
 * @return The pinned entry point, or the C call's status as the error.
 */
[[nodiscard]] inline expected<symbol, status> lookup(std::string_view routine, width w) {
    const wrapper_detail::c_str r(routine);
    if (!r.ok()) { return unexpected(status::bad_value); }
    void (*fn)() = nullptr;
    const blasius_status st = blasius_lookup(r.get(), w, &fn);
    return wrapper_detail::found(st, fn);
}

/**
 * @brief Raw lookup: a symbol exactly as given, in the Active provider of a
 *        dense width (blasius_lookup_raw()).
 * @param name The provider's own symbol name.
 * @param w    The width.
 * @return The pinned entry point, or the C call's status as the error.
 */
[[nodiscard]] inline expected<symbol, status> lookup_raw(std::string_view name, width w) {
    const wrapper_detail::c_str n(name);
    if (!n.ok()) { return unexpected(status::bad_value); }
    void (*fn)() = nullptr;
    const blasius_status st = blasius_lookup_raw(n.get(), w, &fn);
    return wrapper_detail::found(st, fn);
}

/**
 * @brief Named lookup: spec lookup in the provider `spec` names, prepared as
 *        a Swap would but not published (blasius_lookup_named()).
 * @param spec    The provider.
 * @param w       The width.
 * @param routine A canonical spec name.
 * @return The pinned entry point, or the C call's status as the error.
 */
[[nodiscard]] inline expected<symbol, status> lookup_named(const provider_spec& spec, width w, std::string_view routine) {
    const wrapper_detail::c_spec c(spec);
    const wrapper_detail::c_str r(routine);
    if (!c.ok() || !r.ok()) { return unexpected(status::bad_value); }
    void (*fn)() = nullptr;
    const blasius_status st = blasius_lookup_named(c.get(), w, r.get(), &fn);
    return wrapper_detail::found(st, fn);
}

/**
 * @brief Spec lookup, typed.
 * @tparam Sig The routine's function type.
 * @param routine A canonical spec name.
 * @param w       The width.
 * @return The entry point as `Sig*`, or the C call's status as the error.
 *
 * @code
 * auto ddot = blasius::lookup<double(int, const double*, int, const double*, int)>(
 *     "cblas_ddot", blasius::width::lp64);
 * if (ddot) { double d = (*ddot)(n, x, 1, y, 1); }
 * @endcode
 */
template <class Sig>
[[nodiscard]] expected<Sig*, status> lookup(std::string_view routine, width w)
    requires std::is_function_v<Sig>
{
    return lookup(routine, w).transform([](symbol s) { return s.as<Sig>(); });
}
/**
 * @brief Raw lookup, typed.
 * @tparam Sig The symbol's function type.
 * @param name The provider's own symbol name.
 * @param w    The width.
 * @return The entry point as `Sig*`, or the C call's status as the error.
 */
template <class Sig>
[[nodiscard]] expected<Sig*, status> lookup_raw(std::string_view name, width w)
    requires std::is_function_v<Sig>
{
    return lookup_raw(name, w).transform([](symbol s) { return s.as<Sig>(); });
}
/**
 * @brief Named lookup, typed.
 * @tparam Sig The routine's function type.
 * @param spec    The provider.
 * @param w       The width.
 * @param routine A canonical spec name.
 * @return The entry point as `Sig*`, or the C call's status as the error.
 */
template <class Sig>
[[nodiscard]] expected<Sig*, status> lookup_named(const provider_spec& spec, width w, std::string_view routine)
    requires std::is_function_v<Sig>
{
    return lookup_named(spec, w, routine).transform([](symbol s) { return s.as<Sig>(); });
}

/**
 * @brief Every Gap of a dense Slot's Active provider, and where each goes
 *        (blasius_get_coverage()). Never resolves an empty Slot.
 * @param s A dense Slot.
 * @return The coverage, owned; or the C call's status as the error.
 */
[[nodiscard]] inline expected<coverage, status> get_coverage(slot s) {
    std::vector<unsigned char> buf(4096);
    blasius_coverage c{};
    const blasius_status st = wrapper_detail::with_buffer(
        buf, [&](void* b, std::size_t cap, std::size_t* needed) { return blasius_get_coverage(s, &c, b, cap, needed); });
    if (st != BLASIUS_STATUS_OK) { return unexpected(st); }
    coverage out;
    out.active_provider = wrapper_detail::owned(c.active_provider);
    out.baseline_provider = wrapper_detail::owned(c.baseline_provider);
    out.routine_count = c.routine_count;
    out.native_count = c.native_count;
    out.adapter_count = c.adapter_count;
    out.gaps.reserve(c.n_gaps);
    for (std::size_t i = 0; i < c.n_gaps; ++i) {
        out.gaps.push_back(wrapper_detail::from_c(c.gaps[i]));
    }
    return out;
}

/**
 * @brief The route of one dispatched routine on a dense width (blasius_get_route()).
 * @param routine A canonical spec name.
 * @param w       The width.
 * @return The route, owned; or the C call's status as the error.
 */
[[nodiscard]] inline expected<routine_route, status> get_route(std::string_view routine, width w) {
    const wrapper_detail::c_str r(routine);
    if (!r.ok()) { return unexpected(status::bad_value); }
    std::vector<unsigned char> buf{};
    blasius_routine_route c{};
    const blasius_status st = wrapper_detail::with_buffer(
        buf, [&](void* b, std::size_t cap, std::size_t* needed) { return blasius_get_route(r.get(), w, &c, b, cap, needed); });
    if (st != BLASIUS_STATUS_OK) { return unexpected(st); }
    return wrapper_detail::from_c(c);
}

/**
 * @brief The Bypasses the read-only Consumer scan found at dense `s`'s most recent publish (a Swap,
 *        or first use); `status::no_provider` before that.
 *
 * A Swap that found any returned `status::swapped_with_bypass`.
 *
 * @param s A dense Slot.
 * @return The Bypasses, owned; or the C call's status as the error.
 */
[[nodiscard]] inline expected<std::vector<bypass>, status> get_bypasses(slot s) {
    std::vector<unsigned char> buf{};
    blasius_bypass_report c{};
    const blasius_status st = wrapper_detail::with_buffer(
        buf, [&](void* b, std::size_t cap, std::size_t* needed) { return blasius_get_bypasses(s, &c, b, cap, needed); });
    if (st != BLASIUS_STATUS_OK) { return unexpected(st); }
    return wrapper_detail::from_c(c);
}

/**
 * @brief The Bypasses among every module loaded now, linked to BLASius or not
 *        (blasius_scan_bypasses()): what a program served through a drop-in library still calls
 *        elsewhere.
 *
 * Scans at each call and opens no provider.
 *
 * @param s A dense Slot.
 * @return The Bypasses, owned; or the C call's status as the error, `status::unsupported` where
 *         there is no such scan (it needs Linux).
 */
[[nodiscard]] inline expected<std::vector<bypass>, status> scan_bypasses(slot s) {
    std::vector<unsigned char> buf{};
    blasius_bypass_report c{};
    const blasius_status st = wrapper_detail::with_buffer(
        buf, [&](void* b, std::size_t cap, std::size_t* needed) { return blasius_scan_bypasses(s, &c, b, cap, needed); });
    if (st != BLASIUS_STATUS_OK) { return unexpected(st); }
    return wrapper_detail::from_c(c);
}

/**
 * @brief Open, now, the Active and Baseline provider of every configured Slot.
 *
 * One entry per configured Slot (dense LP64, dense ILP64, sparse LP64, sparse ILP64 order); each
 * entry's status says how that Slot fared.
 *
 * @return The entries, or the C call's status as the error.
 */
[[nodiscard]] inline expected<std::vector<slot_status>, status> load_all() {
    std::vector<blasius_slot_status> c(4);
    for (int attempt = 0; attempt < 4; ++attempt) {
        std::size_t needed = 0;
        const blasius_status st = blasius_load_all(c.data(), c.size(), &needed);
        if (st == BLASIUS_STATUS_OK) {
            std::vector<slot_status> out;
            out.reserve(needed);
            for (std::size_t i = 0; i < needed; ++i) {
                out.push_back({.slot = c[i].slot, .status = c[i].status});
            }
            return out;
        }
        if (st != BLASIUS_STATUS_BUFFER_TOO_SMALL || needed <= c.size()) { return unexpected(st); }
        c.resize(needed);
    }
    return unexpected(status::buffer_too_small);
}

/**
 * @brief What this libblasius was built with (see build_info).
 *
 * Process-wide; never opens a provider or waits on a lookup.
 *
 * @return The build facts, or the C call's status as the error.
 */
[[nodiscard]] inline expected<build_info, status> get_build_info() {
    blasius_build_info c{};
    const blasius_status st = blasius_get_build_info(&c);
    if (st != BLASIUS_STATUS_OK) { return unexpected(st); }
    build_info out;
    out.lapacke_adapter = c.lapacke_adapter != 0;
    out.adapter_pin_slots = c.adapter_pin_slots;
    out.adapter_pin_slots_used = {c.adapter_pin_slots_used[BLASIUS_WIDTH_LP64], c.adapter_pin_slots_used[BLASIUS_WIDTH_ILP64]};
    out.adapter_pin_cap = c.adapter_pin_cap;
    return out;
}

// ======================================================= thread endpoint ====

/**
 * @brief Set the thread count of every provider, now and later (blasius_set_num_threads()).
 * @param n The thread count; 0 or more.
 * @return The status as the value when the call succeeded (`ok`, `shadowed` or `swapped_with_bypass`), else as the error.
 */
[[nodiscard]] inline expected<status, status> set_num_threads(int n) { return wrapper_detail::result(blasius_set_num_threads(n)); }

/**
 * @brief BLASius's requested thread count (blasius_get_num_threads()): never a provider's own, and
 *        never loads one.
 * @return The count (the resolved one for a request of 0); 0 when none has been requested.
 */
[[nodiscard]] inline int get_num_threads() noexcept { return blasius_get_num_threads(); }

/**
 * @brief The thread limit a tool should report (blasius_get_effective_num_threads()): the requested
 *        count, else the Active provider's own count as the calling thread sees it, else the physical
 *        cores. Read-only: it never loads a provider.
 * @return A count of 1 or more.
 */
[[nodiscard]] inline int get_effective_num_threads() noexcept { return blasius_get_effective_num_threads(); }

/**
 * @brief The library version, for diagnostics only.
 * @return "MAJOR.MINOR.PATCH".
 */
[[nodiscard]] inline std::string_view version() noexcept { return wrapper_detail::view(blasius_version()); }

// ================================================================ sparse ====

/**
 * @brief A human-readable name for a sparse status.
 * @param s The status.
 * @return A static name.
 */
[[nodiscard]] inline std::string_view sparse_status_string(sparse_status s) noexcept {
    return wrapper_detail::view(blasius_sparse_status_string(s));
}

/**
 * @brief The Active sparse provider of a width: the one a matrix created now
 *        would bind to.
 * @param w The width.
 * @return "reference", "mkl", ...; empty when the configured provider can't be used and
 *         `sparse.on_missing` (or `on_missing`) refuses a fallback
 */
[[nodiscard]] inline std::string_view sparse_provider_name(width w) noexcept {
    return wrapper_detail::view(blasius_sparse_provider_name(w));
}

namespace wrapper_detail {

/**
 * @brief A C sparse status as an `expected<void, sparse_status>`.
 * @param st The C status.
 * @return A value exactly on ::BLASIUS_SPARSE_OK.
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_result(blasius_sparse_status st) {
    if (st == BLASIUS_SPARSE_OK) { return {}; }
    return unexpected(static_cast<sparse_status>(st));
}

/** @brief A descriptor in which nothing is set. */
[[nodiscard]] constexpr sparse_desc empty_sparse_desc() noexcept {
    return {}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
}

} // namespace wrapper_detail

/**
 * @brief A sparse matrix handle (::blasius_sparse_mat): move-only, destroyed in
 *        the destructor.
 *
 * RAII over the C handle. It is a view: the arrays it was created from are borrowed and must
 * outlive it. Their structure must not change while it lives; after changing the values, call
 * values_changed(). One handle is used by one thread at a time, a `const` one included; the other
 * rules are in blasius_sparse.h. A default-constructed or moved-from handle holds no matrix.
 */
class sparse_mat {
  public:
    /** @brief A handle that holds no matrix. */
    sparse_mat() noexcept = default;
    sparse_mat(const sparse_mat&) = delete;
    sparse_mat& operator=(const sparse_mat&) = delete;
    /**
     * @brief Take the matrix from `o`, which is left holding none.
     * @param o The handle moved from.
     */
    sparse_mat(sparse_mat&& o) noexcept :
        mat_(std::exchange(o.mat_, nullptr)), desc_(std::exchange(o.desc_, wrapper_detail::empty_sparse_desc())) {}
    /**
     * @brief Destroy this matrix, then take the one from `o`.
     * @param o The handle moved from; left holding none.
     * @return `*this`.
     */
    sparse_mat& operator=(sparse_mat&& o) noexcept {
        if (this != &o) {
            destroy();
            mat_ = std::exchange(o.mat_, nullptr);
            desc_ = std::exchange(o.desc_, wrapper_detail::empty_sparse_desc());
        }
        return *this;
    }
    /** @brief Destroy the matrix (never the borrowed arrays). */
    ~sparse_mat() { destroy(); }

    /** @brief Whether the handle holds a matrix. */
    [[nodiscard]] explicit operator bool() const noexcept { return mat_ != nullptr; }
    /**
     * @brief The C handle, for a C call.
     * @return The handle; null when none is held.
     */
    [[nodiscard]] const blasius_sparse_mat* get() const noexcept { return mat_; }
    /**
     * @brief The number of rows.
     * @return 0 when no matrix is held.
     */
    [[nodiscard]] long long rows() const noexcept { return desc_.rows; }
    /**
     * @brief The number of columns.
     * @return 0 when no matrix is held.
     */
    [[nodiscard]] long long cols() const noexcept { return desc_.cols; }
    /**
     * @brief The datatype.
     * @return The enumerator of `sparse_create()`'s descriptor; 0, which is no datatype, when no matrix is held.
     */
    [[nodiscard]] sparse_dtype dtype() const noexcept { return desc_.dtype; }
    /**
     * @brief The width of the offsets.
     * @return `lp64` for `int`, `ilp64` for ::blasius_int64.
     */
    [[nodiscard]] width offset_width() const noexcept { return desc_.offset_width; }
    /**
     * @brief The width of the indices.
     * @return As offset_width().
     */
    [[nodiscard]] width index_width() const noexcept { return desc_.index_width; }

    /**
     * @brief The provider the matrix is bound to (blasius_sparse_matrix_provider_name()).
     * @return "reference", "mkl", ...; empty when no matrix is held.
     */
    [[nodiscard]] std::string_view provider_name() const noexcept {
        return wrapper_detail::view(blasius_sparse_matrix_provider_name(mat_));
    }
    /**
     * @brief The provider that ran the last operation (blasius_sparse_matrix_last_provider_name()):
     *        other than provider_name() when the Baseline provider served one that provider lacks.
     * @return "reference", "mkl", ...; empty before the first operation, and when no matrix is held.
     */
    [[nodiscard]] std::string_view last_provider_name() const noexcept {
        return wrapper_detail::view(blasius_sparse_matrix_last_provider_name(mat_));
    }

    /**
     * @brief Use the values now in the borrowed array (blasius_sparse_values_changed()).
     *
     * Call it after changing them and before the next operation. It drops what optimize() prepared.
     *
     * @return Nothing on success. After an error other than `invalid_arg` the matrix stays usable,
     *         served by the Baseline provider.
     */
    [[nodiscard]] expected<void, sparse_status> values_changed() {
        return wrapper_detail::sparse_result(blasius_sparse_values_changed(mat_));
    }

    /**
     * @brief Let the provider prepare for calls to come (blasius_sparse_optimize()).
     * @param hint The calls to prepare for.
     * @return Nothing on success, also when the provider has nothing to prepare.
     *
     * @code
     * blasius::sparse_hint h{};
     * h.task = blasius::sparse_task::spmv;
     * h.expected_calls = 1000;
     * (void)a.optimize(h);
     * @endcode
     */
    [[nodiscard]] expected<void, sparse_status> optimize(const sparse_hint& hint) {
        return wrapper_detail::sparse_result(blasius_sparse_optimize(mat_, &hint));
    }

  private:
    friend expected<sparse_mat, sparse_status> sparse_create(const sparse_desc& desc);

    /**
     * @brief Adopt a C handle; only sparse_create() makes one.
     * @param m    The handle; this object destroys it.
     * @param desc What it was created from.
     */
    sparse_mat(blasius_sparse_mat* m, const sparse_desc& desc) noexcept : mat_(m), desc_(desc) {}

    /** @brief Destroy the held matrix, if any, and hold none. */
    void destroy() noexcept {
        if (mat_ != nullptr) { (void)blasius_sparse_destroy(mat_); }
        mat_ = nullptr;
    }

    blasius_sparse_mat* mat_ = nullptr;                      /**< The C handle; null when none is held. */
    sparse_desc desc_ = wrapper_detail::empty_sparse_desc(); /**< What it was created from, for the operations' checks. */
};

namespace wrapper_detail {

/**
 * @brief Entries a (rows x cols) block with leading dimension ld spans; -1 when the shape is one
 *        the C call rejects anyway.
 */
[[nodiscard]] constexpr long long dense_extent(sparse_layout layout, long long rows, long long cols, long long ld) noexcept {
    const long long lines = layout == sparse_layout::col_major ? cols : rows;
    const long long length = layout == sparse_layout::col_major ? rows : cols;
    if (rows < 0 || cols < 0 || ld < length) { return -1; }
    return rows == 0 || cols == 0 ? 0 : ((lines - 1) * ld) + length;
}

/**
 * @brief Whether a span of `have` entries covers `need` (always, for a
 *        negative `need`: the C call rejects that shape itself).
 * @param have The span's size.
 * @param need The entries needed, or -1.
 * @return Whether the span is long enough.
 */
[[nodiscard]] constexpr bool fits(std::size_t have, long long need) noexcept { return need < 0 || std::cmp_less_equal(need, have); }

/**
 * @brief The descriptor of a CSR matrix over the caller's arrays.
 * @return The descriptor, or `invalid_arg` when the arrays' sizes do not agree.
 */
template <class Index>
[[nodiscard]] expected<sparse_desc, sparse_status> csr_desc(sparse_dtype dtype, width w, Index rows, Index cols,
                                                            std::span<const Index> row_ptr, std::span<const Index> col_ind,
                                                            const void* values, std::size_t nnz) {
    if (rows < 0 || row_ptr.size() != static_cast<unsigned long long>(rows) + 1 || col_ind.size() != nnz) {
        return unexpected(sparse_status::invalid_arg);
    }
    sparse_desc d{}; // NOLINT(bugprone-invalid-enum-default-initialization): zero means not set
    d.dtype = dtype;
    d.offset_width = w;
    d.index_width = w;
    d.rows = rows;
    d.cols = cols;
    d.nnz = static_cast<blasius_int64>(nnz);
    d.offsets = row_ptr.data();
    d.indices = col_ind.data();
    d.values = values;
    return d;
}

/** @brief The common body of the sparse_spmv() and sparse_trsv() overloads: check the spans against the matrix, then make the C call. */
template <class T, class Call>
[[nodiscard]] expected<void, sparse_status> spmv(sparse_op op, const sparse_mat& a, std::span<const T> x, std::span<T> y, Call&& call) {
    const bool t = op != sparse_op::no_trans; // an op the wrapper does not know gets the transposed check
    if (!fits(x.size(), t ? a.rows() : a.cols()) || !fits(y.size(), t ? a.cols() : a.rows())) {
        return unexpected(sparse_status::invalid_arg);
    }
    return sparse_result(std::forward<Call>(call)());
}

/** @brief The common body of the sparse_spmm() and sparse_trsm() overloads: check the spans against the shapes, then make the C call. */
template <class T, class Call>
[[nodiscard]] expected<void, sparse_status> spmm(sparse_layout layout, sparse_op op, const sparse_mat& a, std::span<const T> b,
                                                 blasius_int64 ncols_b, blasius_int64 ldb, std::span<T> c, blasius_int64 ldc, Call&& call) {
    const bool t = op != sparse_op::no_trans; // an op the wrapper does not know gets the transposed check
    const long long op_rows = t ? a.cols() : a.rows();
    const long long op_cols = t ? a.rows() : a.cols();
    // B has op(A)'s columns as its rows.
    // NOLINTNEXTLINE(readability-suspicious-call-argument): op_cols is B's row count, not swapped
    if (!fits(b.size(), dense_extent(layout, op_cols, ncols_b, ldb)) || !fits(c.size(), dense_extent(layout, op_rows, ncols_b, ldc))) {
        return unexpected(sparse_status::invalid_arg);
    }
    return sparse_result(std::forward<Call>(call)());
}

} // namespace wrapper_detail

/**
 * @brief Create a matrix view from a descriptor (blasius_sparse_create()).
 *
 * The descriptor holds plain pointers, so the arrays' sizes are not checked: prefer
 * sparse_create_csr() for a matrix it can describe.
 *
 * @param desc The matrix.
 * @return The handle, or why not: `unsupported` for a valid descriptor that is not served yet.
 */
[[nodiscard]] inline expected<sparse_mat, sparse_status> sparse_create(const sparse_desc& desc) {
    blasius_sparse_mat* m = nullptr;
    const blasius_sparse_status st = blasius_sparse_create(&m, &desc);
    if (st != BLASIUS_SPARSE_OK) { return unexpected(static_cast<sparse_status>(st)); }
    return sparse_mat(m, desc);
}

/**
 * @brief Create a CSR matrix view in double precision, with 32-bit indices.
 *
 * There is an overload per datatype and index width; the spans choose it.
 *
 * The arrays are borrowed, under the rules of ::sparse_mat. Mismatched sizes are
 * `sparse_status::invalid_arg`; the structure itself is not checked.
 *
 * @param rows    The number of rows.
 * @param cols    The number of columns.
 * @param row_ptr `rows + 1` offsets.
 * @param col_ind One column index per stored entry, zero-based.
 * @param values  One value per stored entry (nnz is `values.size()`).
 * @return The handle, or why not.
 *
 * @code
 * const int row_ptr[] = {0, 1, 2}, col_ind[] = {0, 1};
 * const double values[] = {1.0, 1.0}, x[] = {3.0, 4.0};
 * double y[2];
 * if (auto a = blasius::sparse_create_csr(2, 2, row_ptr, col_ind, values)) {
 *     (void)blasius::sparse_spmv(blasius::sparse_op::no_trans, 1.0, *a, x, 0.0, y);
 * }
 * @endcode
 */
[[nodiscard]] inline expected<sparse_mat, sparse_status> sparse_create_csr(int rows, int cols, std::span<const int> row_ptr,
                                                                           std::span<const int> col_ind, std::span<const double> values) {
    const auto d = wrapper_detail::csr_desc(sparse_dtype::d, width::lp64, rows, cols, row_ptr, col_ind, values.data(), values.size());
    if (!d) { return unexpected(d.error()); }
    return sparse_create(*d);
}

/**
 * @brief Create a CSR matrix view in double precision, with 64-bit indices.
 *
 * The indices are ::blasius_int64, as the C function's are: `int64_t` unless
 * `BLASIUS_INT64` respells it.
 *
 * @param rows    The number of rows.
 * @param cols    The number of columns.
 * @param row_ptr `rows + 1` offsets.
 * @param col_ind One column index per stored entry, zero-based.
 * @param values  One value per stored entry.
 * @return The handle, or why not.
 */
[[nodiscard]] inline expected<sparse_mat, sparse_status> sparse_create_csr(blasius_int64 rows, blasius_int64 cols,
                                                                           std::span<const blasius_int64> row_ptr,
                                                                           std::span<const blasius_int64> col_ind,
                                                                           std::span<const double> values) {
    const auto d = wrapper_detail::csr_desc(sparse_dtype::d, width::ilp64, rows, cols, row_ptr, col_ind, values.data(), values.size());
    if (!d) { return unexpected(d.error()); }
    return sparse_create(*d);
}

/**
 * @brief Create a CSR matrix view in single precision, with 32-bit indices.
 * @param rows    The number of rows.
 * @param cols    The number of columns.
 * @param row_ptr `rows + 1` offsets.
 * @param col_ind One column index per stored entry, zero-based.
 * @param values  One value per stored entry.
 * @return The handle, or why not.
 */
[[nodiscard]] inline expected<sparse_mat, sparse_status> sparse_create_csr(int rows, int cols, std::span<const int> row_ptr,
                                                                           std::span<const int> col_ind, std::span<const float> values) {
    const auto d = wrapper_detail::csr_desc(sparse_dtype::s, width::lp64, rows, cols, row_ptr, col_ind, values.data(), values.size());
    if (!d) { return unexpected(d.error()); }
    return sparse_create(*d);
}

/**
 * @brief Create a CSR matrix view in single precision, with 64-bit indices.
 * @param rows    The number of rows.
 * @param cols    The number of columns.
 * @param row_ptr `rows + 1` offsets.
 * @param col_ind One column index per stored entry, zero-based.
 * @param values  One value per stored entry.
 * @return The handle, or why not.
 */
[[nodiscard]] inline expected<sparse_mat, sparse_status> sparse_create_csr(blasius_int64 rows, blasius_int64 cols,
                                                                           std::span<const blasius_int64> row_ptr,
                                                                           std::span<const blasius_int64> col_ind,
                                                                           std::span<const float> values) {
    const auto d = wrapper_detail::csr_desc(sparse_dtype::s, width::ilp64, rows, cols, row_ptr, col_ind, values.data(), values.size());
    if (!d) { return unexpected(d.error()); }
    return sparse_create(*d);
}

/**
 * @brief Create a CSR matrix view in single-precision complex, with 32-bit indices.
 * @param rows    The number of rows.
 * @param cols    The number of columns.
 * @param row_ptr `rows + 1` offsets.
 * @param col_ind One column index per stored entry, zero-based.
 * @param values  One value per stored entry.
 * @return The handle, or why not.
 */
[[nodiscard]] inline expected<sparse_mat, sparse_status> sparse_create_csr(int rows, int cols, std::span<const int> row_ptr,
                                                                           std::span<const int> col_ind,
                                                                           std::span<const std::complex<float>> values) {
    const auto d = wrapper_detail::csr_desc(sparse_dtype::c, width::lp64, rows, cols, row_ptr, col_ind, values.data(), values.size());
    if (!d) { return unexpected(d.error()); }
    return sparse_create(*d);
}

/**
 * @brief Create a CSR matrix view in single-precision complex, with 64-bit indices.
 * @param rows    The number of rows.
 * @param cols    The number of columns.
 * @param row_ptr `rows + 1` offsets.
 * @param col_ind One column index per stored entry, zero-based.
 * @param values  One value per stored entry.
 * @return The handle, or why not.
 */
[[nodiscard]] inline expected<sparse_mat, sparse_status> sparse_create_csr(blasius_int64 rows, blasius_int64 cols,
                                                                           std::span<const blasius_int64> row_ptr,
                                                                           std::span<const blasius_int64> col_ind,
                                                                           std::span<const std::complex<float>> values) {
    const auto d = wrapper_detail::csr_desc(sparse_dtype::c, width::ilp64, rows, cols, row_ptr, col_ind, values.data(), values.size());
    if (!d) { return unexpected(d.error()); }
    return sparse_create(*d);
}

/**
 * @brief Create a CSR matrix view in double-precision complex, with 32-bit indices.
 * @param rows    The number of rows.
 * @param cols    The number of columns.
 * @param row_ptr `rows + 1` offsets.
 * @param col_ind One column index per stored entry, zero-based.
 * @param values  One value per stored entry.
 * @return The handle, or why not.
 */
[[nodiscard]] inline expected<sparse_mat, sparse_status> sparse_create_csr(int rows, int cols, std::span<const int> row_ptr,
                                                                           std::span<const int> col_ind,
                                                                           std::span<const std::complex<double>> values) {
    const auto d = wrapper_detail::csr_desc(sparse_dtype::z, width::lp64, rows, cols, row_ptr, col_ind, values.data(), values.size());
    if (!d) { return unexpected(d.error()); }
    return sparse_create(*d);
}

/**
 * @brief Create a CSR matrix view in double-precision complex, with 64-bit indices.
 * @param rows    The number of rows.
 * @param cols    The number of columns.
 * @param row_ptr `rows + 1` offsets.
 * @param col_ind One column index per stored entry, zero-based.
 * @param values  One value per stored entry.
 * @return The handle, or why not.
 */
[[nodiscard]] inline expected<sparse_mat, sparse_status> sparse_create_csr(blasius_int64 rows, blasius_int64 cols,
                                                                           std::span<const blasius_int64> row_ptr,
                                                                           std::span<const blasius_int64> col_ind,
                                                                           std::span<const std::complex<double>> values) {
    const auto d = wrapper_detail::csr_desc(sparse_dtype::z, width::ilp64, rows, cols, row_ptr, col_ind, values.data(), values.size());
    if (!d) { return unexpected(d.error()); }
    return sparse_create(*d);
}

/**
 * @brief Sparse matrix times vector, `y = alpha * op(A) * x + beta * y`, in double precision.
 *
 * There is an overload per datatype; the spans choose it.
 * @param op    Which form of `A` to apply.
 * @param alpha Scales `op(A) * x`.
 * @param a     The matrix.
 * @param x     `op(A)`-columns entries.
 * @param beta  Scales `y`; 0 makes `y` write-only.
 * @param y     `op(A)`-rows entries.
 * @return Nothing on success, else why not: `invalid_arg` for a short span, `type_mismatch` for a
 *         matrix of another datatype.
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_spmv(sparse_op op, double alpha, const sparse_mat& a, std::span<const double> x,
                                                               double beta, std::span<double> y) {
    return wrapper_detail::spmv(op, a, x, y, [&] { return blasius_sparse_spmv_d(op, alpha, a.get(), x.data(), beta, y.data()); });
}

/**
 * @brief Sparse matrix times vector, `y = alpha * op(A) * x + beta * y`, in single precision.
 * @param op    Which form of `A` to apply.
 * @param alpha Scales `op(A) * x`.
 * @param a     The matrix.
 * @param x     `op(A)`-columns entries.
 * @param beta  Scales `y`; 0 makes `y` write-only.
 * @param y     `op(A)`-rows entries.
 * @return Nothing on success, else why not: `invalid_arg` for a short span, `type_mismatch` for a
 *         matrix of another datatype.
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_spmv(sparse_op op, float alpha, const sparse_mat& a, std::span<const float> x,
                                                               float beta, std::span<float> y) {
    return wrapper_detail::spmv(op, a, x, y, [&] { return blasius_sparse_spmv_s(op, alpha, a.get(), x.data(), beta, y.data()); });
}

/**
 * @brief Sparse matrix times vector, `y = alpha * op(A) * x + beta * y`, in single-precision complex.
 * @param op    Which form of `A` to apply.
 * @param alpha Scales `op(A) * x`.
 * @param a     The matrix.
 * @param x     `op(A)`-columns entries.
 * @param beta  Scales `y`; 0 makes `y` write-only.
 * @param y     `op(A)`-rows entries.
 * @return Nothing on success, else why not: `invalid_arg` for a short span, `type_mismatch` for a
 *         matrix of another datatype.
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_spmv(sparse_op op, std::complex<float> alpha, const sparse_mat& a,
                                                               std::span<const std::complex<float>> x, std::complex<float> beta,
                                                               std::span<std::complex<float>> y) {
    return wrapper_detail::spmv(op, a, x, y, [&] { return blasius_sparse_spmv_c(op, &alpha, a.get(), x.data(), &beta, y.data()); });
}

/**
 * @brief Sparse matrix times vector, `y = alpha * op(A) * x + beta * y`, in double-precision complex.
 * @param op    Which form of `A` to apply.
 * @param alpha Scales `op(A) * x`.
 * @param a     The matrix.
 * @param x     `op(A)`-columns entries.
 * @param beta  Scales `y`; 0 makes `y` write-only.
 * @param y     `op(A)`-rows entries.
 * @return Nothing on success, else why not: `invalid_arg` for a short span, `type_mismatch` for a
 *         matrix of another datatype.
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_spmv(sparse_op op, std::complex<double> alpha, const sparse_mat& a,
                                                               std::span<const std::complex<double>> x, std::complex<double> beta,
                                                               std::span<std::complex<double>> y) {
    return wrapper_detail::spmv(op, a, x, y, [&] { return blasius_sparse_spmv_z(op, &alpha, a.get(), x.data(), &beta, y.data()); });
}

/**
 * @brief Sparse matrix times dense matrix, `C = alpha * op(A) * B + beta * C`, in double precision.
 *
 * There is an overload per datatype; the spans choose it.
 * @param layout  How `B` and `C` are stored.
 * @param op      Which form of `A` to apply.
 * @param alpha   Scales `op(A) * B`.
 * @param a       The matrix.
 * @param b       `B`: `op(A)`-columns by `ncols_b`.
 * @param ncols_b The number of columns of `B` and `C`.
 * @param ldb     The leading dimension of `B`.
 * @param beta    Scales `C`; 0 makes `C` write-only.
 * @param c       `C`: `op(A)`-rows by `ncols_b`.
 * @param ldc     The leading dimension of `C`.
 * @return Nothing on success, else why not: `invalid_arg` for a short span, `type_mismatch` for a
 *         matrix of another datatype.
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_spmm(sparse_layout layout, sparse_op op, double alpha, const sparse_mat& a,
                                                               std::span<const double> b, blasius_int64 ncols_b, blasius_int64 ldb,
                                                               double beta, std::span<double> c, blasius_int64 ldc) {
    return wrapper_detail::spmm(layout, op, a, b, ncols_b, ldb, c, ldc, [&] {
        return blasius_sparse_spmm_d(layout, op, alpha, a.get(), b.data(), ncols_b, ldb, beta, c.data(), ldc);
    });
}

/**
 * @brief Sparse matrix times dense matrix, `C = alpha * op(A) * B + beta * C`, in single precision.
 * @param layout  How `B` and `C` are stored.
 * @param op      Which form of `A` to apply.
 * @param alpha   Scales `op(A) * B`.
 * @param a       The matrix.
 * @param b       `B`: `op(A)`-columns by `ncols_b`.
 * @param ncols_b The number of columns of `B` and `C`.
 * @param ldb     The leading dimension of `B`.
 * @param beta    Scales `C`; 0 makes `C` write-only.
 * @param c       `C`: `op(A)`-rows by `ncols_b`.
 * @param ldc     The leading dimension of `C`.
 * @return Nothing on success, else why not: `invalid_arg` for a short span, `type_mismatch` for a
 *         matrix of another datatype.
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_spmm(sparse_layout layout, sparse_op op, float alpha, const sparse_mat& a,
                                                               std::span<const float> b, blasius_int64 ncols_b, blasius_int64 ldb,
                                                               float beta, std::span<float> c, blasius_int64 ldc) {
    return wrapper_detail::spmm(layout, op, a, b, ncols_b, ldb, c, ldc, [&] {
        return blasius_sparse_spmm_s(layout, op, alpha, a.get(), b.data(), ncols_b, ldb, beta, c.data(), ldc);
    });
}

/**
 * @brief Sparse matrix times dense matrix, `C = alpha * op(A) * B + beta * C`, in single-precision complex.
 * @param layout  How `B` and `C` are stored.
 * @param op      Which form of `A` to apply.
 * @param alpha   Scales `op(A) * B`.
 * @param a       The matrix.
 * @param b       `B`: `op(A)`-columns by `ncols_b`.
 * @param ncols_b The number of columns of `B` and `C`.
 * @param ldb     The leading dimension of `B`.
 * @param beta    Scales `C`; 0 makes `C` write-only.
 * @param c       `C`: `op(A)`-rows by `ncols_b`.
 * @param ldc     The leading dimension of `C`.
 * @return Nothing on success, else why not: `invalid_arg` for a short span, `type_mismatch` for a
 *         matrix of another datatype.
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_spmm(sparse_layout layout, sparse_op op, std::complex<float> alpha,
                                                               const sparse_mat& a, std::span<const std::complex<float>> b,
                                                               blasius_int64 ncols_b, blasius_int64 ldb, std::complex<float> beta,
                                                               std::span<std::complex<float>> c, blasius_int64 ldc) {
    return wrapper_detail::spmm(layout, op, a, b, ncols_b, ldb, c, ldc, [&] {
        return blasius_sparse_spmm_c(layout, op, &alpha, a.get(), b.data(), ncols_b, ldb, &beta, c.data(), ldc);
    });
}

/**
 * @brief Sparse matrix times dense matrix, `C = alpha * op(A) * B + beta * C`, in double-precision complex.
 * @param layout  How `B` and `C` are stored.
 * @param op      Which form of `A` to apply.
 * @param alpha   Scales `op(A) * B`.
 * @param a       The matrix.
 * @param b       `B`: `op(A)`-columns by `ncols_b`.
 * @param ncols_b The number of columns of `B` and `C`.
 * @param ldb     The leading dimension of `B`.
 * @param beta    Scales `C`; 0 makes `C` write-only.
 * @param c       `C`: `op(A)`-rows by `ncols_b`.
 * @param ldc     The leading dimension of `C`.
 * @return Nothing on success, else why not: `invalid_arg` for a short span, `type_mismatch` for a
 *         matrix of another datatype.
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_spmm(sparse_layout layout, sparse_op op, std::complex<double> alpha,
                                                               const sparse_mat& a, std::span<const std::complex<double>> b,
                                                               blasius_int64 ncols_b, blasius_int64 ldb, std::complex<double> beta,
                                                               std::span<std::complex<double>> c, blasius_int64 ldc) {
    return wrapper_detail::spmm(layout, op, a, b, ncols_b, ldb, c, ldc, [&] {
        return blasius_sparse_spmm_z(layout, op, &alpha, a.get(), b.data(), ncols_b, ldb, &beta, c.data(), ldc);
    });
}

/**
 * @brief Triangular solve with one right-hand side: the `x` for which `op(A) * x = alpha * b`, in double precision.
 *
 * There is an overload per datatype; the spans choose it.
 * @param op    Which form of `A` to solve with.
 * @param alpha Scales `b`.
 * @param a     The matrix: triangular, from sparse_create().
 * @param b     The right-hand side.
 * @param x     The solution; must not overlap `b`.
 * @return Nothing on success, else why not: `invalid_arg` for a short span or a matrix that is not
 *         triangular, `singular` for a zero on the diagonal, `type_mismatch` for a matrix of another
 *         datatype.
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_trsv(sparse_op op, double alpha, const sparse_mat& a, std::span<const double> b,
                                                               std::span<double> x) {
    return wrapper_detail::spmv(op, a, b, x, [&] { return blasius_sparse_trsv_d(op, alpha, a.get(), b.data(), x.data()); });
}

/**
 * @brief Triangular solve with one right-hand side: the `x` for which `op(A) * x = alpha * b`, in single precision.
 * @param op    Which form of `A` to solve with.
 * @param alpha Scales `b`.
 * @param a     The matrix: triangular, from sparse_create().
 * @param b     The right-hand side.
 * @param x     The solution; must not overlap `b`.
 * @return Nothing on success, else why not: `invalid_arg` for a short span or a matrix that is not
 *         triangular, `singular` for a zero on the diagonal, `type_mismatch` for a matrix of another
 *         datatype.
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_trsv(sparse_op op, float alpha, const sparse_mat& a, std::span<const float> b,
                                                               std::span<float> x) {
    return wrapper_detail::spmv(op, a, b, x, [&] { return blasius_sparse_trsv_s(op, alpha, a.get(), b.data(), x.data()); });
}

/**
 * @brief Triangular solve with one right-hand side: the `x` for which `op(A) * x = alpha * b`, in single-precision complex.
 * @param op    Which form of `A` to solve with.
 * @param alpha Scales `b`.
 * @param a     The matrix: triangular, from sparse_create().
 * @param b     The right-hand side.
 * @param x     The solution; must not overlap `b`.
 * @return Nothing on success, else why not: `invalid_arg` for a short span or a matrix that is not
 *         triangular, `singular` for a zero on the diagonal, `type_mismatch` for a matrix of another
 *         datatype.
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_trsv(sparse_op op, std::complex<float> alpha, const sparse_mat& a,
                                                               std::span<const std::complex<float>> b, std::span<std::complex<float>> x) {
    return wrapper_detail::spmv(op, a, b, x, [&] { return blasius_sparse_trsv_c(op, &alpha, a.get(), b.data(), x.data()); });
}

/**
 * @brief Triangular solve with one right-hand side: the `x` for which `op(A) * x = alpha * b`, in double-precision complex.
 * @param op    Which form of `A` to solve with.
 * @param alpha Scales `b`.
 * @param a     The matrix: triangular, from sparse_create().
 * @param b     The right-hand side.
 * @param x     The solution; must not overlap `b`.
 * @return Nothing on success, else why not: `invalid_arg` for a short span or a matrix that is not
 *         triangular, `singular` for a zero on the diagonal, `type_mismatch` for a matrix of another
 *         datatype.
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_trsv(sparse_op op, std::complex<double> alpha, const sparse_mat& a,
                                                               std::span<const std::complex<double>> b, std::span<std::complex<double>> x) {
    return wrapper_detail::spmv(op, a, b, x, [&] { return blasius_sparse_trsv_z(op, &alpha, a.get(), b.data(), x.data()); });
}

/**
 * @brief Triangular solve with many right-hand sides: the `X` for which `op(A) * X = alpha * B`, in double precision.
 *
 * There is an overload per datatype; the spans choose it.
 * @param layout How `B` and `X` are stored.
 * @param op     Which form of `A` to solve with.
 * @param alpha  Scales `B`.
 * @param a      The matrix: triangular, from sparse_create().
 * @param b      `B`: `A`-rows by `ncols`.
 * @param ncols  The number of columns of `B` and `X`.
 * @param ldb    The leading dimension of `B`.
 * @param x      `X`: `A`-rows by `ncols`; must not overlap `B`.
 * @param ldx    The leading dimension of `X`.
 * @return As sparse_trsv().
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_trsm(sparse_layout layout, sparse_op op, double alpha, const sparse_mat& a,
                                                               std::span<const double> b, blasius_int64 ncols, blasius_int64 ldb,
                                                               std::span<double> x, blasius_int64 ldx) {
    return wrapper_detail::spmm(layout, op, a, b, ncols, ldb, x, ldx,
                                [&] { return blasius_sparse_trsm_d(layout, op, alpha, a.get(), b.data(), ncols, ldb, x.data(), ldx); });
}

/**
 * @brief Triangular solve with many right-hand sides: the `X` for which `op(A) * X = alpha * B`, in single precision.
 * @param layout How `B` and `X` are stored.
 * @param op     Which form of `A` to solve with.
 * @param alpha  Scales `B`.
 * @param a      The matrix: triangular, from sparse_create().
 * @param b      `B`: `A`-rows by `ncols`.
 * @param ncols  The number of columns of `B` and `X`.
 * @param ldb    The leading dimension of `B`.
 * @param x      `X`: `A`-rows by `ncols`; must not overlap `B`.
 * @param ldx    The leading dimension of `X`.
 * @return As sparse_trsv().
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_trsm(sparse_layout layout, sparse_op op, float alpha, const sparse_mat& a,
                                                               std::span<const float> b, blasius_int64 ncols, blasius_int64 ldb,
                                                               std::span<float> x, blasius_int64 ldx) {
    return wrapper_detail::spmm(layout, op, a, b, ncols, ldb, x, ldx,
                                [&] { return blasius_sparse_trsm_s(layout, op, alpha, a.get(), b.data(), ncols, ldb, x.data(), ldx); });
}

/**
 * @brief Triangular solve with many right-hand sides: the `X` for which `op(A) * X = alpha * B`, in single-precision complex.
 * @param layout How `B` and `X` are stored.
 * @param op     Which form of `A` to solve with.
 * @param alpha  Scales `B`.
 * @param a      The matrix: triangular, from sparse_create().
 * @param b      `B`: `A`-rows by `ncols`.
 * @param ncols  The number of columns of `B` and `X`.
 * @param ldb    The leading dimension of `B`.
 * @param x      `X`: `A`-rows by `ncols`; must not overlap `B`.
 * @param ldx    The leading dimension of `X`.
 * @return As sparse_trsv().
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_trsm(sparse_layout layout, sparse_op op, std::complex<float> alpha,
                                                               const sparse_mat& a, std::span<const std::complex<float>> b,
                                                               blasius_int64 ncols, blasius_int64 ldb, std::span<std::complex<float>> x,
                                                               blasius_int64 ldx) {
    return wrapper_detail::spmm(layout, op, a, b, ncols, ldb, x, ldx,
                                [&] { return blasius_sparse_trsm_c(layout, op, &alpha, a.get(), b.data(), ncols, ldb, x.data(), ldx); });
}

/**
 * @brief Triangular solve with many right-hand sides: the `X` for which `op(A) * X = alpha * B`, in double-precision complex.
 * @param layout How `B` and `X` are stored.
 * @param op     Which form of `A` to solve with.
 * @param alpha  Scales `B`.
 * @param a      The matrix: triangular, from sparse_create().
 * @param b      `B`: `A`-rows by `ncols`.
 * @param ncols  The number of columns of `B` and `X`.
 * @param ldb    The leading dimension of `B`.
 * @param x      `X`: `A`-rows by `ncols`; must not overlap `B`.
 * @param ldx    The leading dimension of `X`.
 * @return As sparse_trsv().
 */
[[nodiscard]] inline expected<void, sparse_status> sparse_trsm(sparse_layout layout, sparse_op op, std::complex<double> alpha,
                                                               const sparse_mat& a, std::span<const std::complex<double>> b,
                                                               blasius_int64 ncols, blasius_int64 ldb, std::span<std::complex<double>> x,
                                                               blasius_int64 ldx) {
    return wrapper_detail::spmm(layout, op, a, b, ncols, ldb, x, ldx,
                                [&] { return blasius_sparse_trsm_z(layout, op, &alpha, a.get(), b.data(), ncols, ldb, x.data(), ldx); });
}

namespace wrapper_detail {

/** @brief The datatype whose values are @p T. */
template <class T>
[[nodiscard]] consteval sparse_dtype sparse_dtype_of() {
    if constexpr (std::is_same_v<T, float>) {
        return sparse_dtype::s;
    } else if constexpr (std::is_same_v<T, double>) {
        return sparse_dtype::d;
    } else if constexpr (std::is_same_v<T, std::complex<float>>) {
        return sparse_dtype::c;
    } else {
        static_assert(std::is_same_v<T, std::complex<double>>, "values are float, double or std::complex of one, and not const");
        return sparse_dtype::z;
    }
}

/** @brief The width whose offsets or indices are @p T. */
template <class T>
[[nodiscard]] consteval width index_width_of() {
    static_assert(std::is_same_v<T, int> || std::is_same_v<T, long> || std::is_same_v<T, long long>,
                  "offsets and indices are int or a 64-bit integer, and not const");
    static_assert(sizeof(T) == 4 || sizeof(T) == 8);
    return sizeof(T) == 8 ? width::ilp64 : width::lp64;
}

} // namespace wrapper_detail

namespace wrapper_detail {
struct planner;
} // namespace wrapper_detail

/**
 * @brief A planned matrix (::blasius_sparse_plan), from sparse_convert_plan(),
 *        sparse_convert_bsr_plan(), sparse_spgemm_plan() or sparse_add_plan(): move-only,
 *        destroyed in the destructor.
 *
 * The matrix must outlive the last fill(). A default-constructed or moved-from object holds no plan.
 */
class sparse_plan {
  public:
    /** @brief An object that holds no plan. */
    sparse_plan() noexcept = default;

    /** @brief Whether the object holds a plan. */
    [[nodiscard]] explicit operator bool() const noexcept { return plan_ != nullptr; }
    /**
     * @brief The number of entries of the result (BSR: of blocks), so the size of `indices`.
     * @return 0 when no plan is held.
     */
    [[nodiscard]] std::size_t nnz() const noexcept { return static_cast<std::size_t>(shape_.nnz); }
    /**
     * @brief The size of `values`.
     * @return nnz(), times the size of a block for BSR.
     */
    [[nodiscard]] std::size_t values_size() const noexcept {
        if (shape_.format != sparse_format::bsr) { return nnz(); }
        return nnz() * static_cast<std::size_t>(shape_.block_rows) * static_cast<std::size_t>(shape_.block_cols);
    }
    /**
     * @brief The size of `offsets`.
     * @return One more than there are rows (CSC: columns; BSR: block rows); nnz() for COO; 0 when no plan is held.
     */
    [[nodiscard]] std::size_t offsets_size() const noexcept {
        if (!plan_) { return 0; }
        if (shape_.format == sparse_format::coo) { return nnz(); }
        if (shape_.format == sparse_format::bsr) { return static_cast<std::size_t>(shape_.rows / shape_.block_rows) + 1; }
        return static_cast<std::size_t>(shape_.format == sparse_format::csc ? shape_.cols : shape_.rows) + 1;
    }

    /**
     * @brief Write the result into the caller's arrays (blasius_sparse_plan_fill()).
     * @param offsets offsets_size() integers, of the type of the matrix's offsets.
     * @param indices nnz() integers, of the type of the matrix's indices.
     * @param values  values_size() values, of the matrix's datatype.
     * @return Nothing on success, else why not, with the arrays untouched: `invalid_arg` for a short
     *         array, `type_mismatch` for another element type than the matrix has.
     */
    template <std::ranges::contiguous_range Offsets, std::ranges::contiguous_range Indices, std::ranges::contiguous_range Values>
    [[nodiscard]] expected<void, sparse_status> fill(Offsets&& offsets, Indices&& indices, Values&& values) {
        const std::span o{offsets};
        const std::span i{indices};
        const std::span v{values};
        if (wrapper_detail::index_width_of<typename decltype(o)::element_type>() != shape_.offset_width ||
            wrapper_detail::index_width_of<typename decltype(i)::element_type>() != shape_.index_width ||
            wrapper_detail::sparse_dtype_of<typename decltype(v)::element_type>() != shape_.dtype) {
            return unexpected(sparse_status::type_mismatch);
        }
        if (o.size() < offsets_size() || i.size() < nnz() || v.size() < values_size()) { return unexpected(sparse_status::invalid_arg); }
        return wrapper_detail::sparse_result(blasius_sparse_plan_fill(plan_.get(), o.data(), i.data(), v.data()));
    }

  private:
    friend struct wrapper_detail::planner;

    /** @brief Frees the C plan. */
    struct destroyer {
        /** @brief Free @p p. */
        void operator()(blasius_sparse_plan* p) const noexcept { (void)blasius_sparse_plan_destroy(p); }
    };

    std::unique_ptr<blasius_sparse_plan, destroyer> plan_;    /**< The C plan; null when none is held. */
    sparse_desc shape_ = wrapper_detail::empty_sparse_desc(); /**< The result's format, sizes and types; no arrays. */
};

namespace wrapper_detail {

/** @brief The common body of the plan functions. */
struct planner {
    /**
     * @brief Make a plan of a CSR matrix, unless @p call says otherwise.
     * @param op_a Which form of @p a has the rows of the result.
     * @param a    The matrix whose datatype and integer types the result has.
     * @param op_b Which form of @p b has its columns.
     * @param b    The other matrix, or @p a.
     * @param call `call(plan, shape)` makes the C call, with `&shape.nnz`, and completes the result's format.
     * @return The plan, or why there is none.
     */
    template <class Call>
    [[nodiscard]] static expected<sparse_plan, sparse_status> run(sparse_op op_a, const sparse_mat& a, sparse_op op_b, const sparse_mat& b,
                                                                  Call&& call) {
        sparse_plan out;
        out.shape_.dtype = a.dtype();
        out.shape_.offset_width = a.offset_width();
        out.shape_.index_width = a.index_width();
        out.shape_.rows = op_a == sparse_op::no_trans ? a.rows() : a.cols();
        out.shape_.cols = op_b == sparse_op::no_trans ? b.cols() : b.rows();
        blasius_sparse_plan* plan = nullptr;
        const blasius_sparse_status st = call(&plan, out.shape_);
        if (st != BLASIUS_SPARSE_OK) { return unexpected(static_cast<sparse_status>(st)); }
        out.plan_.reset(plan);
        return out;
    }
};

} // namespace wrapper_detail

/**
 * @brief Plan a conversion: `op(A)` as arrays of another format, or of the same one in order
 *        (blasius_sparse_convert_plan(), which has the rules).
 *
 * @param op     Which form of `A` to convert.
 * @param a      The matrix. It must outlive the last sparse_plan::fill(); moving its handle is fine.
 * @param format The format of the result: `csr`, `csc` or `coo`; for BSR see sparse_convert_bsr_plan().
 * @return The plan, or why not.
 *
 * @code
 * // The CSC arrays of a double-precision matrix with 32-bit indices.
 * if (auto plan = blasius::sparse_convert_plan(blasius::sparse_op::no_trans, a, blasius::sparse_format::csc)) {
 *     std::vector<int> col_ptr(plan->offsets_size()), row_ind(plan->nnz());
 *     std::vector<double> values(plan->nnz());
 *     (void)plan->fill(col_ptr, row_ind, values);
 * }
 * @endcode
 */
[[nodiscard]] inline expected<sparse_plan, sparse_status> sparse_convert_plan(sparse_op op, const sparse_mat& a, sparse_format format) {
    return wrapper_detail::planner::run(op, a, op, a, [&](blasius_sparse_plan** plan, sparse_desc& shape) {
        shape.format = format;
        return blasius_sparse_convert_plan(plan, op, a.get(), format, &shape.nnz);
    });
}

/**
 * @brief Plan a conversion to BSR: `op(A)` in dense blocks (blasius_sparse_convert_bsr_plan()).
 *
 * @param op           Which form of `A` to convert.
 * @param a            The matrix. It must outlive the last sparse_plan::fill().
 * @param block_rows   The rows of a block.
 * @param block_cols   The columns of a block.
 * @param block_layout How each block is to be stored.
 * @return The plan, whose sparse_plan::values_size() has room for the blocks, or why not.
 */
[[nodiscard]] inline expected<sparse_plan, sparse_status> sparse_convert_bsr_plan(sparse_op op, const sparse_mat& a, int block_rows,
                                                                                  int block_cols, sparse_layout block_layout) {
    return wrapper_detail::planner::run(op, a, op, a, [&](blasius_sparse_plan** plan, sparse_desc& shape) {
        shape.format = sparse_format::bsr;
        shape.block_rows = block_rows;
        shape.block_cols = block_cols;
        return blasius_sparse_convert_bsr_plan(plan, op, a.get(), block_rows, block_cols, block_layout, &shape.nnz);
    });
}

/**
 * @brief Plan a product: `op(A) * op(B)` in CSR, with the columns of each row in order
 *        (blasius_sparse_spgemm_plan(), which has the rules).
 *
 * @param op_a Which form of `A` to multiply.
 * @param a    The matrix `A`. Both matrices must outlive the last sparse_plan::fill().
 * @param op_b Which form of `B` to multiply by.
 * @param b    The matrix `B`.
 * @return The plan, or why not.
 *
 * @code
 * // C = A * B, of double-precision matrices with 32-bit indices.
 * using enum blasius::sparse_op;
 * if (auto plan = blasius::sparse_spgemm_plan(no_trans, a, no_trans, b)) {
 *     std::vector<int> row_ptr(plan->offsets_size()), col_ind(plan->nnz());
 *     std::vector<double> values(plan->nnz());
 *     (void)plan->fill(row_ptr, col_ind, values);
 * }
 * @endcode
 */
[[nodiscard]] inline expected<sparse_plan, sparse_status> sparse_spgemm_plan(sparse_op op_a, const sparse_mat& a, sparse_op op_b,
                                                                             const sparse_mat& b) {
    return wrapper_detail::planner::run(op_a, a, op_b, b, [&](blasius_sparse_plan** plan, sparse_desc& shape) {
        return blasius_sparse_spgemm_plan(plan, op_a, a.get(), op_b, b.get(), &shape.nnz);
    });
}

/**
 * @brief Plan a sum: `alpha * op(A) + B` in CSR, with the columns of each row in order, in double
 *        precision (blasius_sparse_add_plan_d(), which has the rules).
 *
 * @param op    Which form of `A` to add.
 * @param alpha Scales `op(A)`; its type must be the matrices' datatype.
 * @param a     The matrix `A`. Both matrices must outlive the last sparse_plan::fill().
 * @param b     The matrix `B`.
 * @return The plan, or why not.
 */
[[nodiscard]] inline expected<sparse_plan, sparse_status> sparse_add_plan(sparse_op op, double alpha, const sparse_mat& a,
                                                                          const sparse_mat& b) {
    return wrapper_detail::planner::run(op, a, sparse_op::no_trans, b, [&](blasius_sparse_plan** plan, sparse_desc& shape) {
        return blasius_sparse_add_plan_d(plan, op, alpha, a.get(), b.get(), &shape.nnz);
    });
}
/**
 * @brief Plan a sum: `alpha * op(A) + B` in CSR, in single precision. As the double-precision overload
 *        (blasius_sparse_add_plan_s()).
 *
 * @param op    Which form of `A` to add.
 * @param alpha Scales `op(A)`; its type must be the matrices' datatype.
 * @param a     The matrix `A`. Both matrices must outlive the last sparse_plan::fill().
 * @param b     The matrix `B`.
 * @return The plan, or why not.
 */
[[nodiscard]] inline expected<sparse_plan, sparse_status> sparse_add_plan(sparse_op op, float alpha, const sparse_mat& a,
                                                                          const sparse_mat& b) {
    return wrapper_detail::planner::run(op, a, sparse_op::no_trans, b, [&](blasius_sparse_plan** plan, sparse_desc& shape) {
        return blasius_sparse_add_plan_s(plan, op, alpha, a.get(), b.get(), &shape.nnz);
    });
}
/**
 * @brief Plan a sum: `alpha * op(A) + B` in CSR, in single-precision complex. As the double-precision overload
 *        (blasius_sparse_add_plan_c()).
 *
 * @param op    Which form of `A` to add.
 * @param alpha Scales `op(A)`; its type must be the matrices' datatype.
 * @param a     The matrix `A`. Both matrices must outlive the last sparse_plan::fill().
 * @param b     The matrix `B`.
 * @return The plan, or why not.
 */
[[nodiscard]] inline expected<sparse_plan, sparse_status> sparse_add_plan(sparse_op op, std::complex<float> alpha, const sparse_mat& a,
                                                                          const sparse_mat& b) {
    return wrapper_detail::planner::run(op, a, sparse_op::no_trans, b, [&](blasius_sparse_plan** plan, sparse_desc& shape) {
        return blasius_sparse_add_plan_c(plan, op, &alpha, a.get(), b.get(), &shape.nnz);
    });
}
/**
 * @brief Plan a sum: `alpha * op(A) + B` in CSR, in double-precision complex. As the double-precision overload
 *        (blasius_sparse_add_plan_z()).
 *
 * @param op    Which form of `A` to add.
 * @param alpha Scales `op(A)`; its type must be the matrices' datatype.
 * @param a     The matrix `A`. Both matrices must outlive the last sparse_plan::fill().
 * @param b     The matrix `B`.
 * @return The plan, or why not.
 */
[[nodiscard]] inline expected<sparse_plan, sparse_status> sparse_add_plan(sparse_op op, std::complex<double> alpha, const sparse_mat& a,
                                                                          const sparse_mat& b) {
    return wrapper_detail::planner::run(op, a, sparse_op::no_trans, b, [&](blasius_sparse_plan** plan, sparse_desc& shape) {
        return blasius_sparse_add_plan_z(plan, op, &alpha, a.get(), b.get(), &shape.nnz);
    });
}

// ============================================== 64-bit pointer arguments ====

namespace wrapper_detail {

/**
 * @brief A signed 64-bit integer type other than through int64_t: `long` (where it is 64 bits) or
 *        `long long`.
 */
template <class T>
inline constexpr bool signed_int64 = (std::is_same_v<T, long> || std::is_same_v<T, long long>) && sizeof(T) == 8;

} // namespace wrapper_detail

/**
 * @brief A `blasius_int64*` parameter of the pointer overloads.
 *
 * Built from a `long*`
 * or a `long long*` (whichever 64-bit spelling the caller has) and passed on
 * without a copy. The overloads are chosen only when the C prototype does not
 * already match, so an exact pointer still calls the C routine directly.
 */
class int64_ptr {
  public:
    /**
     * @brief Take any signed 64-bit pointer spelling.
     * @tparam T `long` (where 64-bit) or `long long`.
     * @param p The pointer; passed on without a copy.
     */
    template <class T>
        requires wrapper_detail::signed_int64<T>
    int64_ptr(T* p) noexcept :
        p_(reinterpret_cast<blasius_int64*>(p)) {
    } // NOLINT(google-explicit-constructor): implicit by design, so any 64-bit pointer spelling converts
    /** @brief A null pointer argument. */
    int64_ptr(std::nullptr_t) noexcept {
    } // NOLINT(google-explicit-constructor): implicit by design, so any 64-bit pointer spelling converts

    /**
     * @brief The pointer, as the C prototype takes it.
     * @return The pointer.
     */
    [[nodiscard]] blasius_int64* get() const noexcept { return p_; }

  private:
    blasius_int64* p_ = nullptr;
};

/** @brief The same for a `const blasius_int64*` parameter; takes const or non-const pointers. */
class const_int64_ptr {
  public:
    /**
     * @brief Take any signed 64-bit pointer spelling, const or not.
     * @tparam T `long` or `long long`, possibly const.
     * @param p The pointer; passed on without a copy.
     */
    template <class T>
        requires wrapper_detail::signed_int64<std::remove_const_t<T>>
    const_int64_ptr(T* p) noexcept :
        p_(reinterpret_cast<const blasius_int64*>(p)) {
    } // NOLINT(google-explicit-constructor): implicit by design, so any 64-bit pointer spelling converts
    /** @brief A null pointer argument. */
    const_int64_ptr(std::nullptr_t) noexcept {
    } // NOLINT(google-explicit-constructor): implicit by design, so any 64-bit pointer spelling converts

    /**
     * @brief The pointer, as the C prototype takes it.
     * @return The pointer.
     */
    [[nodiscard]] const blasius_int64* get() const noexcept { return p_; }

  private:
    const blasius_int64* p_ = nullptr;
};

// NOLINTEND(readability-redundant-member-init)
#ifdef BLASIUS_DOXYGEN
} // namespace blasius
#elif BLASIUS_HAS_STD_EXPECTED
} // namespace blasius::inline std_expected
#else
} // namespace blasius::inline own_expected
#endif

/*
 * The 64-bit pointer overloads (ADR 0002), at global scope beside the C
 * declarations they overload, generated from the .inc tables
 * (blasius_int64_overloads.inc, tools/gen_int64_overloads.py). For every
 * routine with an index-integer pointer parameter:
 *
 *   blasius_X_64   always (the prefixed spelling);
 *   X_64           unless BLASIUS_PREFIXED;
 *   X              with BLASIUS_ILP64, unless BLASIUS_PREFIXED.
 *
 * Each forwards to the C declaration of the same name, so it references the
 * symbol that name binds to in the chosen mode. Where blasius.h maps names
 * through macros (a compiler without asm labels), X_64 and X are macros for
 * blasius_X_64, so its overload serves them.
 */
#define BLASIUS_INT             blasius_int64
#define BLASIUS_INT64_PTR       ::blasius::int64_ptr
#define BLASIUS_CONST_INT64_PTR ::blasius::const_int64_ptr

#define BL_PTR_FN(ret, name, params, args) \
    inline ret blasius_##name##_64 params noexcept { return ::blasius_##name##_64 args; }
#include "blasius_int64_overloads.inc"
#undef BL_PTR_FN

#if !defined(BLASIUS_PREFIXED) && !defined(BLASIUS_USE_NAME_MACROS_)
#define BL_PTR_FN(ret, name, params, args) \
    inline ret name##_64 params noexcept { return ::name##_64 args; }
#include "blasius_int64_overloads.inc"
#undef BL_PTR_FN
#ifdef BLASIUS_ILP64
#define BL_PTR_FN(ret, name, params, args) \
    inline ret name params noexcept { return ::name args; }
#include "blasius_int64_overloads.inc"
#undef BL_PTR_FN
#endif
#endif

#undef BLASIUS_CONST_INT64_PTR
#undef BLASIUS_INT64_PTR
#undef BLASIUS_INT

#endif // BLASIUS_HPP
