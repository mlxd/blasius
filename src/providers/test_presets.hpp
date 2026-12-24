// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_presets.hpp
 * @brief Test helper: the load candidate a provider word resolves to, through
 *        the same path configuration takes (resolver preview + generated
 *        presets + providers::candidatesFor), optionally opened from a
 *        fixture library instead of the preset's file.
 *
 * Discovery runs as usual, except that the lib dir a binding would
 * hand in holds an empty stand-in for each of the word's file names,
 * so a word found only that way (scipy-openblas) still yields its
 * preset. Pass `lib_path` to open a fixture instead.
 */
#ifndef BLASIUS_PROVIDERS_TEST_PRESETS_HPP
#define BLASIUS_PROVIDERS_TEST_PRESETS_HPP
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

#include "registry.hpp"
#include "resolver.hpp"

namespace blasius::test {

/**
 * @brief The first load candidate provider word @p word resolves to at @p width, as configuration would build it.
 * @param word     A provider word ("openblas", "mkl").
 * @param width    The index width.
 * @param lib_path When set, the candidate opens this fixture instead of the preset's file.
 * @param platform Whose presets to use.
 * @return The candidate, or an empty ProviderConfig when the word does not resolve.
 *
 * @code
 * const auto cfg = blasius::test::presetConfig("openblas", config::IndexWidth::LP64, FIXTURE_LIB);
 * @endcode
 */
inline config::ProviderConfig presetConfig(std::string_view word, config::IndexWidth width, std::string lib_path = {},
                                           std::optional<presets::Platform> platform = config::hostPlatform()) {
    // No environment and no file: only the preview is used.
    config::resolver_options opts;
    opts.getenv_fn = [](const char*) -> const char* { return nullptr; };
    opts.read_file = [](const std::string&, std::string&) { return false; };
    opts.library_dir = [] { return std::string{}; };
    opts.platform = platform;
    const config::resolver r{opts};
    const auto w = width == config::IndexWidth::ILP64 ? config::width::ilp64 : config::width::lp64;
    provider_spec spec;
    spec.name = word;
    const auto choice = r.preview(config::field::provider, config::make_slot(config::surface::dense, w), w, spec);
    if (!choice) { return {}; }

    providers::DiscoveryContext ctx;
    if (choice->preset && platform) {
        namespace fs = std::filesystem;
        std::error_code ec;
        const auto dir = fs::temp_directory_path(ec) / "blasius-test-presets" / std::string{word};
        fs::create_directories(dir, ec);
        const auto pw = width == config::IndexWidth::ILP64 ? presets::Width::Ilp64 : presets::Width::Lp64;
        for (const auto& a : presets::kArtifacts) {
            if (a.provider != *choice->preset || a.platform != *platform || a.width != pw || a.kind != presets::ArtifactKind::Shared) {
                continue;
            }
            for (const auto file : a.files) {
                if (file.find_first_of("/*?{") == std::string_view::npos) { std::ofstream{dir / std::string{file}}; }
            }
        }
        ctx.binding = [dir](std::string_view, config::IndexWidth) { return std::optional<std::string>{dir.string()}; };
    }
    auto candidates = providers::candidatesFor(*choice, width, platform, ctx);
    if (candidates.empty()) { return {}; }
    auto cfg = candidates.front();
    if (!lib_path.empty()) { cfg.lib_path = std::move(lib_path); }
    return cfg;
}

} // namespace blasius::test

#endif // BLASIUS_PROVIDERS_TEST_PRESETS_HPP
