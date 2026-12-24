// SPDX-License-Identifier: Apache-2.0
/**
 * @file provider_spec.hpp
 * @brief Provider spec: the C++ type, and the text bridge to and from it.
 *
 * A provider spec is one provider identity as configuration states it
 * (see blasius/blasius_provider_spec.h for the grammar and the C layer). This header is
 * the C++20 spelling: the same fields as the C struct, with
 * std::string_view strings and scoped enums. Nothing here throws on
 * invalid input, and the code builds under -fno-exceptions.
 *
 * A string field is "stated" when its view has a non-null data()
 * pointer. A default-constructed view is not stated; an empty view that
 * points at storage is (the spec text `prefix=`). Use is_set() to test.
 */
#ifndef BLASIUS_CONFIG_PROVIDER_SPEC_HPP
#define BLASIUS_CONFIG_PROVIDER_SPEC_HPP

#include <cstdint>
#include <string>
#include <string_view>

#include "blasius/blasius_provider_spec.h"
#include "expected.hpp"

namespace blasius {

/**
 * @brief Why a spec or configuration operation failed (or `ok`).
 *
 * Values match blasius_status.
 */
enum class status : std::uint8_t {
    ok = BLASIUS_STATUS_OK,
    incomplete_identity = BLASIUS_STATUS_INCOMPLETE_IDENTITY, /**< neither name, path nor lib */
    unknown_key = BLASIUS_STATUS_UNKNOWN_KEY,                 /**< a key that is not a spec key */
    bad_value = BLASIUS_STATUS_BAD_VALUE,                     /**< a value the key does not accept */
    buffer_too_small = BLASIUS_STATUS_BUFFER_TOO_SMALL,       /**< caller buffer too small */
    shadowed = BLASIUS_STATUS_SHADOWED,                 /**< recorded, but a higher-ranked request or an earlier default holds the field */
    already_resolved = BLASIUS_STATUS_ALREADY_RESOLVED, /**< the configuration this targets has already resolved */
};

/** @brief How BLASius obtains a provider's entry points. */
enum class binding : std::uint8_t {
    unset = BLASIUS_BINDING_UNSET,
    runtime_load = BLASIUS_BINDING_RUNTIME_LOAD,
    dynamic_link = BLASIUS_BINDING_DYNAMIC_LINK,
    static_link = BLASIUS_BINDING_STATIC_LINK,
    preload = BLASIUS_BINDING_PRELOAD,
};

/**
 * @brief Where a provider's LAPACKE routines come from.
 *
 * `auto_`: native, then Adapter, then Gap.
 */
enum class lapacke : std::uint8_t {
    unset = BLASIUS_LAPACKE_UNSET,
    auto_ = BLASIUS_LAPACKE_AUTO,
    native = BLASIUS_LAPACKE_NATIVE,
    adapter = BLASIUS_LAPACKE_ADAPTER,
};

/**
 * @brief Where a provider's CBLAS routines come from (ADR 0012).
 *
 * `auto_`: native, then Adapter, then Gap, per routine.
 */
enum class cblas : std::uint8_t {
    unset = BLASIUS_CBLAS_UNSET,
    auto_ = BLASIUS_CBLAS_AUTO,
    native = BLASIUS_CBLAS_NATIVE,
    adapter = BLASIUS_CBLAS_ADAPTER,
};

/** @brief OpenMP runtime family a provider is built against. */
enum class omp : std::uint8_t {
    unset = BLASIUS_OMP_UNSET,
    gnu = BLASIUS_OMP_GNU,
    llvm = BLASIUS_OMP_LLVM,
    intel = BLASIUS_OMP_INTEL,
    none = BLASIUS_OMP_NONE,
};

/** @brief Threading variant of a provider. */
enum class threading : std::uint8_t {
    unset = BLASIUS_THREADING_UNSET,
    threaded = BLASIUS_THREADING_THREADED,
    serial = BLASIUS_THREADING_SERIAL,
};

/**
 * @brief How a provider's Fortran-style functions return their result (ADR 0012).
 *
 * Unset means `gnu`; never probed.
 */
enum class fortran_returns : std::uint8_t {
    unset = BLASIUS_FORTRAN_RETURNS_UNSET,
    gnu = BLASIUS_FORTRAN_RETURNS_GNU,     /**< gfortran, Flang: REAL as float, COMPLEX in registers */
    intel = BLASIUS_FORTRAN_RETURNS_INTEL, /**< REAL as float, COMPLEX through a hidden first argument */
    f2c = BLASIUS_FORTRAN_RETURNS_F2C,     /**< REAL as double, COMPLEX through a hidden first argument */
};

/**
 * @brief Hardware a provider runs on.
 *
 * Reserved: only `cpu` exists.
 */
enum class backend : std::uint8_t {
    unset = BLASIUS_BACKEND_UNSET,
    cpu = BLASIUS_BACKEND_CPU,
};

/** @brief True when a string field is stated (has storage), even if it is empty. */
constexpr bool is_set(std::string_view s) noexcept { return s.data() != nullptr; }

/**
 * @brief Whether this build accepts the `lib=` key.
 *
 * Not on macOS: dyld looks for a bare name in the working directory too, so what `lib=` loads would
 * depend on where the program was started.
 */
inline constexpr bool lib_key_supported =
#ifdef __APPLE__
    false;
#else
    true;
#endif

/**
 * @brief One provider identity. Zero-initialised means "nothing stated".
 *
 * Exactly one of `name`, `path` and `lib` is stated in a well-formed spec.
 * The parser accepts any well-formed spec; deciding whether a spec is usable
 * (for instance `all` with a path) is the resolver's job.
 */
struct provider_spec {
    std::string_view name; /**< provider word or "auto" */
    std::string_view path; /**< contains '/'; opened as given */
    std::string_view lib;  /**< leaf name for the loader's search */
    std::string_view prefix;
    std::string_view suffix;
    std::string_view fortran_prefix;
    std::string_view fortran_suffix;
    blasius::binding binding{};
    blasius::lapacke lapacke{};
    blasius::omp omp{};
    blasius::threading threading{};
    blasius::backend backend{};
    blasius::fortran_returns fortran_returns{};
    blasius::cblas cblas{};

    /**
     * @brief Parse spec text: the spec, or the status saying why not.
     *
     * The strings in the returned spec are views into `storage`, which must
     * outlive the spec and must not be moved, copied or resized afterwards
     * (a small string keeps its bytes inside the object).
     */
    [[nodiscard]] static expected<provider_spec, status> parse(std::string_view text, std::string& storage) noexcept;

    /** @brief The spec text, commas escaped, or the status saying why it can not be written. */
    [[nodiscard]] expected<std::string, status> format() const noexcept;

    /** @brief The spec text, or an empty string when the spec can not be formatted. */
    [[nodiscard]] std::string to_string() const;

    /** @brief Field-wise equality, comparing string contents and whether each is stated. */
    friend bool operator==(const provider_spec& a, const provider_spec& b) noexcept;
};

/**
 * @brief The C struct as a C++ view: the strings borrow the C strings (a NULL one is not stated).
 *
 * Enum values are copied unchecked; format() and the resolver refuse one the grammar does not know.
 */
[[nodiscard]] provider_spec from_c(const blasius_provider_spec& c) noexcept;

/**
 * @brief Whether `s` is a provider word as the spec grammar spells one: a letter or '_', then
 *        letters, digits, '_', '.', '+', '-' or '@'.
 */
[[nodiscard]] bool is_provider_word(std::string_view s) noexcept;

} // namespace blasius

#endif // BLASIUS_CONFIG_PROVIDER_SPEC_HPP
