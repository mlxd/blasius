// SPDX-License-Identifier: Apache-2.0
/**
 * @file provider_config.hpp
 * @brief One load candidate for a provider: the library to open at one width
 *        and how its symbols are named.
 *
 * This is what a Swap prepares. It is not configuration: a provider is
 * named by a provider spec (provider_spec.hpp), the configuration
 * resolver (resolver.hpp) merges the sources into one spec per Slot and
 * fills a provider word from the generated presets, and
 * providers::candidatesFor() (registry.hpp) turns that into the
 * ProviderConfig candidates tried in order.
 */
#ifndef BLASIUS_CONFIG_PROVIDER_CONFIG_HPP
#define BLASIUS_CONFIG_PROVIDER_CONFIG_HPP
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "fortran_mangling.hpp"
#include "provider_presets.hpp"

namespace blasius::providers {
struct Registration; // static_registry.hpp
} // namespace blasius::providers

namespace blasius::config {

/** @brief Integer index width of a provider build. */
enum class IndexWidth : std::uint8_t { LP64, ILP64 };

/** @brief Threading layer exposed by a provider. */
enum class ThreadingBackend : std::uint8_t { Unknown, Sequential, OpenMP, PThreads };

/**
 * @brief Where a provider's LAPACKE routines come from (the `lapacke` field of a Provider spec).
 *
 * Part of the provider identity.
 */
enum class LapackeSource : unsigned char {
    Auto,    /**< per routine: native LAPACKE, else the Adapter over its Fortran LAPACK, else a Gap */
    Native,  /**< native LAPACKE only; a missing routine is a Gap */
    Adapter, /**< the Adapter only, even where native LAPACKE exists */
};

/**
 * @brief Where a provider's CBLAS routines come from (the `cblas` field of a Provider spec, ADR
 *        0012): the same three choices as LapackeSource, for the CBLAS Surface.
 *
 * Part of the provider identity.
 */
enum class CblasSource : unsigned char {
    Auto,    /**< per routine: native CBLAS, else the Adapter over its Fortran BLAS, else a Gap */
    Native,  /**< native CBLAS only; a missing routine is a Gap */
    Adapter, /**< the Adapter only, even where native CBLAS exists */
};

/**
 * @brief How a provider's Fortran-style functions return their result: the Fortran return
 *        convention (the `fortran_returns` field of a Provider spec, ADR 0012).
 *
 * Part of the provider identity. Never probed; a preset or the spec states it.
 */
enum class FortranReturns : unsigned char {
    Gnu,   /**< gfortran, Flang: REAL as float, COMPLEX in registers like C _Complex */
    Intel, /**< REAL as float, COMPLEX through a hidden first pointer argument */
    F2c,   /**< f2c, g77: REAL widened to double, COMPLEX through a hidden first pointer argument */
};

/**
 * @brief Location + symbol-naming convention for one provider library.
 *
 * Symbol construction rules (see symbol_modifer.hpp):
 *   C-interface symbol : prefix + base_name + suffix
 *   Fortran symbol     : fortranMangling(cfg).mangle(base_name); without an
 *                        explicit `fortran` rule this is
 *                        prefix + base_name + "_" + suffix
 */
struct ProviderConfig {
    std::string lib_path;
    std::string prefix;
    std::string suffix;
    IndexWidth index_width{IndexWidth::LP64};
    ThreadingBackend threading{ThreadingBackend::Unknown};
    /**
     * @brief Fortran Symbol mangling, when it differs from the rule derived from the C
     *        prefix/suffix (e.g. Accelerate's `$NEWLAPACK`).
     */
    std::optional<FortranMangling> fortran;
    /**
     * @brief Where the LAPACKE routines come from.
     *
     * Without a preset or a stated `lapacke=`, `auto`: a provider loaded by path with only Fortran
     * LAPACK gets LAPACKE through the Adapter.
     */
    LapackeSource lapacke{LapackeSource::Auto};
    /**
     * @brief Where the CBLAS routines come from.
     *
     * Without a preset or a stated `cblas=`, `auto`, as for `lapacke`: a provider loaded by path
     * with only Fortran BLAS gets CBLAS through the Adapter.
     */
    CblasSource cblas{CblasSource::Auto};
    /**
     * @brief How the provider's Fortran-style functions return results, which the Adapters' thunks
     *        follow.
     *
     * `gnu` without a preset or a stated value.
     */
    FortranReturns fortran_returns{FortranReturns::Gnu};

    // Isolation facts (ADR 0001). Presets fill them from the
    // generated provider facts (withPresetFacts); a provider loaded by path
    // without a preset has none of them.

    /** @brief Provider word ("openblas", "mkl", ...); empty for a provider without a preset. */
    std::string provider;
    /**
     * @brief Minimal call run before rebinding, so a provider that loads its layers lazily has them
     *        present (MKL: one length-1 cblas_ddot).
     */
    presets::PrimeHook prime{presets::PrimeHook::None};
    /**
     * @brief The file names (shell globs) of the layers the provider loads itself, from its preset
     *        (MKL's core, threading, interface and CPU layers); empty without one.
     *
     * Rebinding owns a loaded object of these names; with none, it owns the provider's new objects
     * in its own directory instead. Points into the generated presets.
     */
    std::span<const std::string_view> layers;
    /**
     * @brief The provider's own guarded initialiser, called after rebinding to repair a constructor
     *        that a global copy hijacked inside dlopen (OpenBLAS).
     */
    presets::InitHook init{presets::InitHook::None};
    /** @brief OpenMP runtime family the provider is built against; unset when unknown. */
    std::optional<presets::OpenMpFamily> openmp_family;
    /**
     * @brief The thread-count API family the provider's preset states (`thread_control`);
     *        unset for a provider without a preset, whose control API is then found by symbol.
     */
    std::optional<presets::ThreadControl> thread_control;
    /**
     * @brief The provider's LP64 and ILP64 objects export the same names (AOCL, plain OpenBLAS), so
     *        it cannot serve both widths in one process.
     */
    bool same_names_both_widths{false};

    /**
     * @brief `lib_path` leaves its OpenMP runtime undefined and has no DT_NEEDED on it (ArmPL `_mp`), so
     *        prepare preloads the `openmp_family` runtime with `RTLD_GLOBAL` before opening it.
     *
     * Set by discovery for a provider word whose preset states `preload_runtime`, never for the
     * serial file (`threading=serial` preloads nothing). Not part of the provider's identity.
     */
    bool preload_runtime{false};
    /**
     * @brief The serial file to serve instead when the runtime cannot be preloaded, with a Warning
     *        (macOS ArmPL); empty when there is no fallback.
     *
     * Used only where `preload_runtime` is set.
     */
    std::string serial_fallback;

    /**
     * @brief Where discovery found `lib_path` for a provider word, e.g. "vendor env var
     *        $MKLROOT/lib"; empty for a path, a `lib=` leaf or a registration.
     *
     * For messages only: not part of the provider's identity.
     */
    std::string discovered;

    /**
     * @brief A provider linked into a Consumer and registered at build time (static link, ADR
     *        0003): its symbol table.
     *
     * Prepare then opens nothing, skips prime and rebind, and looks every symbol up in this table.
     * Null for a provider opened by path or name. `lib_path` is then the registering object, for
     * messages.
     */
    const providers::Registration* registered{nullptr};

    /**
     * @brief Taken from an object already preloaded into the process, by the `preload` provider
     *        source: prepare adopts the mapped object and never opens one, and
     *        the Binding mode is `preload`.
     *
     * `lib_path` is then the defining object's path.
     */
    bool preloaded{false};
};

/**
 * @brief The platform this build runs on, as the generated presets name it; nullopt on a platform
 *        no preset covers.
 */
constexpr std::optional<presets::Platform> hostPlatform() {
#if defined(__linux__) && defined(__x86_64__)
    return presets::Platform::LinuxX8664;
#elif defined(__linux__) && defined(__aarch64__)
    return presets::Platform::LinuxAarch64;
#elif defined(__APPLE__) && defined(__aarch64__)
    return presets::Platform::MacosArm64;
#elif defined(__APPLE__) && defined(__x86_64__)
    return presets::Platform::MacosX8664;
#else
    return std::nullopt;
#endif
}

/** @brief The LAPACKE source a preset states. */
constexpr LapackeSource lapackeSource(presets::Lapacke preset) {
    switch (preset) {
        case presets::Lapacke::Native: return LapackeSource::Native;
        case presets::Lapacke::Adapter: return LapackeSource::Adapter;
        case presets::Lapacke::Auto: break;
    }
    return LapackeSource::Auto;
}

/** @brief The CBLAS source a preset states. */
constexpr CblasSource cblasSource(presets::Cblas preset) {
    switch (preset) {
        case presets::Cblas::Native: return CblasSource::Native;
        case presets::Cblas::Adapter: return CblasSource::Adapter;
        case presets::Cblas::Auto: break;
    }
    return CblasSource::Auto;
}

/** @brief The Fortran return convention a preset states. */
constexpr FortranReturns fortranReturns(presets::FortranReturns preset) {
    switch (preset) {
        case presets::FortranReturns::Intel: return FortranReturns::Intel;
        case presets::FortranReturns::F2c: return FortranReturns::F2c;
        case presets::FortranReturns::Gnu: break;
    }
    return FortranReturns::Gnu;
}

/**
 * @brief The OpenMP runtime family of the provider `facts` describe: the preset's, except for the
 *        Shipped baseline, whose family is the runtime this build linked.
 *
 * presets/providers.toml states the pthreads build (`none`); an openmp build links `gnu` or `llvm`,
 * and the Swap refusal (ADR 0001) must see that. Defined in src/config/shipped_baseline_build.cpp,
 * next to the generated values.
 */
presets::OpenMpFamily openmpFamily(const presets::ProviderFacts& facts);

/**
 * @brief The thread-control family of the provider `facts` describe: the preset's, except for the
 *        Shipped baseline, whose family is that of the threading variant this build made:
 *        pthreads `openblas`, `openmp`, or `none` for serial.
 */
presets::ThreadControl threadControlFamily(const presets::ProviderFacts& facts);

/**
 * @brief The threading layer of this build's Shipped baseline (BLASIUS_BASELINE_THREADING).
 *
 * Defined in src/config/shipped_baseline_build.cpp.
 */
ThreadingBackend shippedBaselineThreading();

/**
 * @brief `cfg` with the isolation facts of `provider` on `platform` (default: the host's): provider word, prime
 *        and init hooks, layer files, OpenMP family, "same names in both widths" and the preset's LAPACKE and CBLAS
 *        sources and Fortran return convention.
 *
 * Only the provider word is set when the provider has no facts here.
 */
inline ProviderConfig withPresetFacts(ProviderConfig cfg, presets::Provider provider,
                                      std::optional<presets::Platform> platform = hostPlatform()) {
    for (const auto& info : presets::kProviders) {
        if (info.provider == provider) { cfg.provider = std::string{info.word}; }
    }
    const auto* facts = platform ? presets::find_facts(provider, *platform) : nullptr;
    if (facts == nullptr) { return cfg; }
    cfg.prime = facts->prime;
    cfg.layers = facts->layers;
    cfg.init = facts->init;
    cfg.openmp_family = openmpFamily(*facts);
    cfg.thread_control = threadControlFamily(*facts);
    cfg.same_names_both_widths = facts->same_names_both_widths;
    cfg.lapacke = lapackeSource(facts->lapacke);
    cfg.cblas = cblasSource(facts->cblas);
    cfg.fortran_returns = fortranReturns(facts->fortran_returns);
    return cfg;
}

/**
 * @brief The Fortran Symbol mangling in effect for `cfg`: its explicit rule, or the one derived
 *        from its C prefix/suffix.
 */
inline FortranMangling fortranMangling(const ProviderConfig& cfg) {
    return cfg.fortran ? *cfg.fortran : FortranMangling::fromCRule(cfg.prefix, cfg.suffix);
}

} // namespace blasius::config

#endif // BLASIUS_CONFIG_PROVIDER_CONFIG_HPP
