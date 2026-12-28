// SPDX-License-Identifier: Apache-2.0
/**
 * @file discovery.hpp
 * @brief Discovery: where a one-word provider's library is on this machine
 *        (ADR 0007 "One-word providers").
 *
 * Each word's discovery is data: the `discovery` locations of its facts
 * row in the generated presets (presets/providers.toml), tried in order
 * after an explicit path. The first location that holds a file of the
 * word's artifact for this width wins:
 *
 *   1. an explicit path (`path=`, or `lib=` on Linux) in the spec; such a
 *      spec names no word, so it never reaches discovery
 *      (providers::candidatesFor() opens it as given);
 *   2. the vendor environment variable (`MKLROOT`, `ARMPL_LIBRARIES`,
 *      `ARMPL_DIR`, `AOCL_ROOT`), read through the library's secure_env
 *      reader, so a setuid or setgid process ignores it;
 *   3. the lib dir of a pip-installed library, which the Python package hands
 *      in (`scipy-openblas`, `mkl`);
 *   4. the standard install locations, where a glob that finds several
 *      versions takes the highest;
 *   5. the bare loader name, handed to dlopen.
 *
 * A `{threading}` placeholder in a file or directory name selects the
 * threaded variant by default and the serial one under
 * `threading=serial`.
 *
 * Nothing here opens a library: the result is load candidates, in order.
 * Whether one loads is the Swap's business, and a word that finds
 * nothing, or whose library fails to load, is unavailable (Warning and
 * the Baseline provider, or `on_missing=abort`).
 *
 * Thread safety: discover() reads only its arguments and the files it
 * looks at. The binding directories are guarded by a mutex.
 */
#ifndef BLASIUS_PROVIDERS_DISCOVERY_HPP
#define BLASIUS_PROVIDERS_DISCOVERY_HPP
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "provider_config.hpp"
#include "provider_spec.hpp"

namespace blasius::providers {

/**
 * @brief What discovery reads from the process.
 *
 * A default-constructed context reads the real one; tests replace pieces with a fake filesystem
 * root and env.
 */
struct DiscoveryContext {
    /**
     * @brief Reader for the vendor environment variables and `HOME`.
     *
     * Default: config::secure_env, so a setuid or setgid process ignores them, as it ignores every
     * `BLASIUS_*` variable.
     */
    std::function<const char*(const char*)> env;
    /**
     * @brief Prefixed to every absolute install directory and Homebrew keg, as the root of a fake
     *        filesystem.
     *
     * Empty means the real root. Values read from the environment (including `HOME`) are used as
     * they are.
     */
    std::filesystem::path root{};
    /**
     * @brief Whether loader locations are offered.
     *
     * False is a fake filesystem whose loader search finds nothing.
     */
    bool loader = true;
    /**
     * @brief The lib dir a binding handed in for a word and width.
     *
     * Default: bindingDir().
     */
    std::function<std::optional<std::string>(std::string_view word, config::IndexWidth width)> binding;
    /**
     * @brief The platform whose facts rows a Slot's words are looked up in; nullopt offers none.
     *
     * Default: this one. A fake filesystem laid out as another platform's states that platform.
     */
    std::optional<presets::Platform> platform = config::hostPlatform();
};

/** @brief One library discovery found. */
struct Discovered {
    std::string path;                           /**< a full path, or a leaf name for the loader's search */
    const presets::Artifact* artifact{nullptr}; /**< the artifact variant it is, for its mangling */
    presets::LocationKind kind{presets::LocationKind::Loader};
    std::string location; /**< the location as the facts spell it, e.g. "$MKLROOT/lib" */
};

/** @brief What discover() found, and where it looked. */
struct DiscoveryResult {
    /**
     * @brief Load candidates, in the order to try them: every artifact variant found in the first
     *        location that held one, or every loader name.
     *
     * Empty when nothing was found or the word is not offered on the platform.
     */
    std::vector<Discovered> found;
    /**
     * @brief The locations tried without a find, as text for a Warning (e.g. "$MKLROOT/lib
     *        (unset)").
     */
    std::vector<std::string> searched;
    /** @brief The word has facts on this platform. */
    bool offered{false};
};

/**
 * @brief Find `provider`'s shared library for `width` on `platform`, with the `threading` variant
 *        asked for (unset is threaded).
 */
[[nodiscard]] DiscoveryResult discover(presets::Provider provider, presets::Platform platform, config::IndexWidth width,
                                       blasius::threading threading, const DiscoveryContext& ctx = {});

/** @brief How a location kind reads in a message ("vendor env var", ...). */
[[nodiscard]] const char* describe(presets::LocationKind kind) noexcept;

/**
 * @brief "<kind> <location>" ("vendor env var $MKLROOT/lib"), as a Swap's Info line names where a
 *        library was found.
 */
[[nodiscard]] std::string describe(const Discovered& d);

/** @brief The lib dir handed in for `word` at `width` (blasius_private_set_discovery_dir). */
[[nodiscard]] std::optional<std::string> bindingDir(std::string_view word, config::IndexWidth width);

/**
 * @brief Record the lib dir for `word` at `width`, or clear it (`dir` nullopt). bad_value when no
 *        platform's facts give `word` a binding location, or when `dir` is not an absolute path
 *        (discovery never searches the current directory).
 */
[[nodiscard]] status setBindingDir(std::string_view word, config::IndexWidth width, std::optional<std::string_view> dir);

/**
 * @brief Natural version order of two names: runs of digits compare by value, the rest byte by
 *        byte, and a name that is a prefix of the other is lower.
 *
 * True when `a` is lower than `b` ("libmkl_rt.so.2" < "libmkl_rt.so.3", "armpl_24.10" <
 * "armpl_26.07").
 */
[[nodiscard]] bool versionLess(std::string_view a, std::string_view b) noexcept;

} // namespace blasius::providers

#endif // BLASIUS_PROVIDERS_DISCOVERY_HPP
