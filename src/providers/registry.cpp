// SPDX-License-Identifier: Apache-2.0
/**
 * @file registry.cpp
 * @brief The provider registry's implementation: the Shipped baseline search
 *        beside libblasius, the embedded baseline, and turning a provider
 *        choice into load candidates.
 *
 * @see registry.hpp for the Default search (ADR 0007).
 */
#include "registry.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <system_error>

#include "BLProvider.hpp"
#include "build_config.hpp"
#include "static_registry.hpp"

#ifndef _WIN32
#include <dlfcn.h>
#endif

/**
 * @brief The embedded LP64 baseline's anchor (ext/baseline/embedded.c): registers it.
 *
 * Declared in every build but defined only in one with the embedded baseline. It is called only
 * under `if constexpr (build::kEmbeddedBaselineLp64)`, and a call in a discarded branch is not an
 * odr-use, so any other build links without it, at -O0 as well.
 */
extern "C" void blasius_embedded_baseline_lp64();
/** @brief The embedded ILP64 baseline's anchor: registers it. Called as the LP64 one is. */
extern "C" void blasius_embedded_baseline_ilp64();

// Compile-time proof that the provider base handles both index widths.
template class BLVariant<std::int32_t>;
template class BLVariant<std::int64_t>;

namespace blasius::providers {

namespace {

namespace cfg = blasius::config;
namespace fs = std::filesystem;
using blasius::omp;

#ifdef __APPLE__
/** @brief The platform's shared-library extension, for the Shipped baseline's file name. */
constexpr const char* kLibraryExtension = ".dylib";
#else
constexpr const char* kLibraryExtension = ".so";
#endif

/**
 * @brief The `blasius/` directories to look in: next to the module that holds this code, spelled as
 *        it was loaded, then with symlinks resolved.
 *
 * Both are tried because a packager may link libblasius into a directory that holds no baseline, or
 * keep the real file beside it.
 */
[[maybe_unused]] std::vector<fs::path> baselineDirsNextToLibblasius() {
    std::vector<fs::path> dirs;
    if constexpr (build::kShippedBaselineDir.has_value()) {
        // A static libblasius has no file of its own to start from: the build was
        // given an explicit directory (BLASIUS_BASELINE_DIR).
        dirs.emplace_back(*build::kShippedBaselineDir);
    } else {
#ifndef _WIN32
        Dl_info info{};
        if (dladdr(reinterpret_cast<const void*>(&hasShippedBaseline), &info) == 0 || info.dli_fname == nullptr) { return dirs; }
        std::error_code ec;
        const fs::path loaded{info.dli_fname};
        if (const auto abs = fs::absolute(loaded, ec); !ec) { dirs.push_back(abs.parent_path() / "blasius"); }
        if (const auto real = fs::canonical(loaded, ec); !ec) {
            auto dir = real.parent_path() / "blasius";
            if (dirs.empty() || dirs.front() != dir) { dirs.push_back(std::move(dir)); }
        }
#endif
    }
    return dirs;
}

/**
 * @brief The provider a registration stands for at `width`: its preset's facts (an
 *        `openblas@libfoo.so` is still an openblas), and the mangling its table was compiled
 *        against.
 */
cfg::ProviderConfig registeredConfig(const Registration& reg, cfg::IndexWidth width) {
    cfg::ProviderConfig c{};
    c.index_width = width;
    for (const auto& info : presets::kProviders) {
        if (info.word == reg.word) { c = cfg::withPresetFacts(std::move(c), info.provider); }
    }
    c.prefix = reg.prefix;
    c.suffix = reg.suffix;
    c.lib_path = reg.object.empty() ? reg.name : reg.object;
    c.registered = &reg;
    return c;
}

/** @brief Whether this build links a Shipped baseline into libblasius, at either width. */
constexpr bool kEmbeddedBaseline = build::kEmbeddedBaselineLp64 || build::kEmbeddedBaselineIlp64;

/**
 * @brief The embedded Shipped baseline (BLASIUS_BASELINE_LINK=embedded): linked into the module
 *        that holds this code and registered there (ADR 0003), so it is the `shipped-baseline`
 *        registration whose object is this module, whatever name it got.
 *
 * Calling the anchors is what links the registration objects into a static Consumer, and registers
 * them even before their own constructors have run; a repeat registration changes nothing.
 * Called only when kEmbeddedBaseline, as baselineDirsNextToLibblasius() is only when not (hence
 * `maybe_unused` on both: the other build names it only in a discarded `if constexpr` branch).
 */
[[maybe_unused]] std::vector<cfg::ProviderConfig> embeddedBaseline(cfg::IndexWidth width) {
    static const bool anchored = [] {
        if constexpr (build::kEmbeddedBaselineLp64) { blasius_embedded_baseline_lp64(); }
        if constexpr (build::kEmbeddedBaselineIlp64) { blasius_embedded_baseline_ilp64(); }
        return true;
    }();
    (void)anchored;
    const void* self = nullptr;
#ifndef _WIN32
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&hasShippedBaseline), &info) != 0) { self = info.dli_fbase; }
#endif
    for (const auto* reg : registrations()) {
        if (reg->word == "shipped-baseline" && reg->width == width && reg->base == self) {
            auto c = registeredConfig(*reg, width);
            c.threading = cfg::shippedBaselineThreading();
            return {std::move(c)};
        }
    }
    return {};
}

} // namespace

bool hasShippedBaseline(cfg::IndexWidth width) {
    return width == cfg::IndexWidth::LP64 ? build::kShippedBaselineLp64 : build::kShippedBaselineIlp64;
}

std::vector<cfg::ProviderConfig> shippedBaselineIn(const fs::path& dir, cfg::IndexWidth width) {
    if (!hasShippedBaseline(width)) { return {}; }
    // ext/baseline: a `blasius_<width>_` prefix on every C and Fortran name.
    const bool ilp64 = width == cfg::IndexWidth::ILP64;
    const std::string file = std::string{ilp64 ? "libblasius_openblas_ilp64" : "libblasius_openblas_lp64"} + kLibraryExtension;
    cfg::ProviderConfig c{
        .lib_path = (dir / file).string(),
        .prefix = ilp64 ? "blasius_ilp64_" : "blasius_lp64_",
        .suffix = "",
        .index_width = width,
        .threading = cfg::shippedBaselineThreading(),
    };
    return {cfg::withPresetFacts(std::move(c), presets::Provider::ShippedBaseline)};
}

std::vector<cfg::ProviderConfig> shippedBaselineCandidates(cfg::IndexWidth width) {
    std::vector<cfg::ProviderConfig> candidates;
    if (!hasShippedBaseline(width)) { return candidates; }
    if constexpr (kEmbeddedBaseline) {
        candidates = embeddedBaseline(width);
    } else {
        for (const auto& dir : baselineDirsNextToLibblasius()) {
            for (auto& candidate : shippedBaselineIn(dir, width)) {
                candidates.push_back(std::move(candidate));
            }
        }
    }
    return candidates;
}

std::vector<cfg::ProviderConfig> baselineCandidates(cfg::IndexWidth width) { return shippedBaselineCandidates(width); }

namespace {

/**
 * @brief `c` with the LAPACKE and CBLAS sources, Fortran return convention and OpenMP family as `choice`
 *        states them, over what a preset gave.
 */
cfg::ProviderConfig withStated(const cfg::provider_choice& choice, cfg::ProviderConfig c) {
    const auto& stated = choice.stated;
    // As stated, else the preset's (the resolver fills it into the
    // effective identity; withPresetFacts has the host's), else `auto`.
    switch (choice.effective.lapacke != blasius::lapacke::unset ? choice.effective.lapacke : stated.lapacke) {
        case blasius::lapacke::native: c.lapacke = cfg::LapackeSource::Native; break;
        case blasius::lapacke::adapter: c.lapacke = cfg::LapackeSource::Adapter; break;
        case blasius::lapacke::auto_: c.lapacke = cfg::LapackeSource::Auto; break;
        case blasius::lapacke::unset: break;
    }
    // The same for the CBLAS source.
    switch (choice.effective.cblas != blasius::cblas::unset ? choice.effective.cblas : stated.cblas) {
        case blasius::cblas::native: c.cblas = cfg::CblasSource::Native; break;
        case blasius::cblas::adapter: c.cblas = cfg::CblasSource::Adapter; break;
        case blasius::cblas::auto_: c.cblas = cfg::CblasSource::Auto; break;
        case blasius::cblas::unset: break;
    }
    // The same for the Fortran return convention; unset everywhere is `gnu`.
    switch (choice.effective.fortran_returns != blasius::fortran_returns::unset ? choice.effective.fortran_returns
                                                                                : stated.fortran_returns) {
        case blasius::fortran_returns::gnu: c.fortran_returns = cfg::FortranReturns::Gnu; break;
        case blasius::fortran_returns::intel: c.fortran_returns = cfg::FortranReturns::Intel; break;
        case blasius::fortran_returns::f2c: c.fortran_returns = cfg::FortranReturns::F2c; break;
        case blasius::fortran_returns::unset: break;
    }
    // A stated omp= wins over the preset's family.
    switch (stated.omp) {
        case omp::gnu: c.openmp_family = presets::OpenMpFamily::Gnu; break;
        case omp::llvm: c.openmp_family = presets::OpenMpFamily::Llvm; break;
        case omp::intel: c.openmp_family = presets::OpenMpFamily::Intel; break;
        case omp::none: c.openmp_family = presets::OpenMpFamily::None; break;
        case omp::unset: break;
    }
    return c;
}

/**
 * @brief `c` with the mangling `choice` states, the artifact's `m` filling what is not stated
 *        (null: plain names).
 */
cfg::ProviderConfig withMangling(const cfg::provider_choice& choice, cfg::ProviderConfig c, const presets::Mangling* m) {
    const auto& stated = choice.stated;
    const auto pick = [](const std::optional<std::string>& v, std::string_view fallback) { return v ? *v : std::string{fallback}; };
    c.prefix = pick(stated.prefix, m != nullptr ? m->c_prefix : std::string_view{});
    c.suffix = pick(stated.suffix, m != nullptr ? m->c_suffix : std::string_view{});
    if (stated.fortran_prefix || stated.fortran_suffix || m != nullptr) {
        c.fortran = cfg::FortranMangling{
            .prefix = pick(stated.fortran_prefix, m != nullptr ? m->f_prefix : std::string_view{c.prefix}),
            .suffix = pick(stated.fortran_suffix, m != nullptr ? m->f_suffix : std::string_view{c.suffix}),
            .trailing_underscore = m != nullptr ? m->f_underscore : true,
        };
    }
    return c;
}

} // namespace

cfg::ProviderConfig candidateFor(const cfg::provider_choice& choice, cfg::IndexWidth width, std::string lib_path,
                                 std::optional<presets::Provider> preset, const presets::Mangling* mangling,
                                 std::optional<presets::Platform> platform) {
    cfg::ProviderConfig base{};
    base.index_width = width;
    // The provider word, hooks and OpenMP family of a preset.
    if (preset) { base = cfg::withPresetFacts(std::move(base), *preset, platform); }
    auto c = withMangling(choice, withStated(choice, std::move(base)), mangling);
    c.lib_path = std::move(lib_path);
    return c;
}

std::vector<cfg::ProviderConfig> candidatesFor(const cfg::provider_choice& choice, cfg::IndexWidth width,
                                               std::optional<presets::Platform> platform, const DiscoveryContext& ctx) {
    const auto& stated = choice.stated;
    if (choice.is_auto || !stated.has_identity()) { return {}; }

    // Static link (ADR 0003): a provider registered under this name comes
    // first, so it shadows a runtime-loadable provider of the same word.
    // `binding` forces one or the other.
    std::vector<cfg::ProviderConfig> out;
    const auto binding = stated.binding;
    if (stated.name && (binding == blasius::binding::unset || binding == blasius::binding::static_link)) {
        flushLog();
        if (const auto* reg = findRegistration(*stated.name, width); reg != nullptr) {
            // withStated leaves the mangling alone: the table was compiled
            // against its own, which a stated one cannot change.
            out.push_back(withStated(choice, registeredConfig(*reg, width)));
        }
    }
    if (binding == blasius::binding::static_link) { return out; }

    if (stated.name && choice.preset == presets::Provider::ShippedBaseline) {
        for (auto& c : baselineCandidates(width)) {
            out.push_back(std::move(c));
        }
        return out;
    }

    // Stated mangling wins; the artifact's fills what is not stated.
    if (stated.path || stated.lib) {
        return {candidateFor(choice, width, stated.path ? *stated.path : *stated.lib, choice.preset, nullptr)};
    }

    // A provider word: what discovery finds for its shared artifacts, with
    // each variant's mangling. A static artifact cannot be opened at run
    // time: it is reached through registration, above.
    if (!choice.preset || !platform) { return out; }
    const auto threading = stated.threading != blasius::threading::unset ? stated.threading : choice.effective.threading;
    const auto* facts = presets::find_facts(*choice.preset, *platform);
    // The threaded file of a provider whose OpenMP runtime is not a DT_NEEDED of it (ArmPL `_mp`) is
    // opened after that runtime is preloaded; the serial file never is.
    const bool preload = facts != nullptr && facts->preload_runtime && threading != blasius::threading::serial;
    const auto serial = preload && facts->serial_fallback
        ? discover(*choice.preset, *platform, width, blasius::threading::serial, ctx).found
        : std::vector<Discovered>{};
    for (const auto& found : discover(*choice.preset, *platform, width, threading, ctx).found) {
        auto c = candidateFor(choice, width, found.path, choice.preset, &found.artifact->mangling, platform);
        c.discovered = describe(found);
        c.preload_runtime = preload;
        // Where the runtime cannot be preloaded: the serial file in the same directory, else the first found.
        const auto dir = fs::path{found.path}.parent_path();
        const auto next = std::ranges::find_if(serial, [&dir](const Discovered& d) { return fs::path{d.path}.parent_path() == dir; });
        if (next != serial.end()) {
            c.serial_fallback = next->path;
        } else if (!serial.empty()) {
            c.serial_fallback = serial.front().path;
        }
        out.push_back(std::move(c));
    }
    return out;
}

std::string searchedFor(const cfg::provider_choice& choice, cfg::IndexWidth width, std::optional<presets::Platform> platform,
                        const DiscoveryContext& ctx) {
    const auto& stated = choice.stated;
    if (choice.is_auto || !stated.name || !choice.preset || stated.path || stated.lib) { return {}; }
    if (!platform) { return "not offered on this platform"; }
    const auto threading = stated.threading != blasius::threading::unset ? stated.threading : choice.effective.threading;
    const auto result = discover(*choice.preset, *platform, width, threading, ctx);
    if (!result.offered) { return "not offered on this platform"; }
    std::string text;
    for (const auto& s : result.searched) {
        text += (text.empty() ? "searched " : ", ") + s;
    }
    return text;
}

} // namespace blasius::providers
