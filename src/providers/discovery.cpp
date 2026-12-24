// SPDX-License-Identifier: Apache-2.0
/**
 * @file discovery.cpp
 * @brief Discovery's implementation: glob expansion, version ordering and the
 *        ordered walk over a word's `discovery` locations.
 *
 * @see discovery.hpp for the search order and its contract.
 */
#include "discovery.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <mutex>
#include <system_error>
#include <utility>

#include "logging.hpp"
#include "resolver.hpp"

namespace blasius::providers {

namespace {

namespace cfg = blasius::config;
namespace fs = std::filesystem;
using presets::LocationKind;

/** @brief The placeholder a location spells for the threaded or serial variant. */
constexpr std::string_view kPlaceholder = "{threading}";

/** @brief Whether @p s holds a glob character (`*` or `?`). */
bool hasGlob(std::string_view s) { return s.find_first_of("*?") != std::string_view::npos; }

/** @brief `*` matches any run of characters and `?` one; nothing else is special. */
bool globMatch(std::string_view pat, std::string_view name) {
    std::size_t p = 0;
    std::size_t n = 0;
    std::size_t star = std::string_view::npos;
    std::size_t resume = 0;
    while (n < name.size()) {
        if (p < pat.size() && (pat[p] == '?' || pat[p] == name[n])) {
            ++p;
            ++n;
        } else if (p < pat.size() && pat[p] == '*') {
            star = p++;
            resume = n;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            n = ++resume;
        } else {
            return false;
        }
    }
    while (p < pat.size() && pat[p] == '*') {
        ++p;
    }
    return p == pat.size();
}

/** @brief @p text with every `{threading}` replaced by @p variant. */
std::string substitute(std::string_view text, std::string_view variant) {
    std::string out{text};
    for (auto at = out.find(kPlaceholder); at != std::string::npos; at = out.find(kPlaceholder, at + variant.size())) {
        out.replace(at, kPlaceholder.size(), variant);
    }
    return out;
}

/**
 * @brief The paths under `base` that `rel` names: each component of `rel` may be a glob.
 *
 * Only existing directories (`want_dir`) or regular files (symlinks followed) are kept, highest
 * version first. `base` is used as it is.
 */
std::vector<fs::path> expand(const fs::path& base, std::string_view rel, bool want_dir) {
    std::vector<fs::path> paths{base};
    for (const auto& part : fs::path{rel}) {
        const auto comp = part.string();
        if (comp.empty() || comp == "/") { continue; }
        std::vector<fs::path> next;
        for (const auto& b : paths) {
            if (!hasGlob(comp)) {
                next.push_back(b / comp);
                continue;
            }
            std::error_code ec;
            for (fs::directory_iterator it{b, ec}, end; !ec && it != end; it.increment(ec)) {
                if (globMatch(comp, it->path().filename().string())) { next.push_back(it->path()); }
            }
        }
        paths = std::move(next);
    }
    std::erase_if(paths, [&](const fs::path& p) {
        std::error_code ec;
        return want_dir ? !fs::is_directory(p, ec) : !fs::is_regular_file(p, ec);
    });
    // Highest version first. versionLess is a total order on distinct names,
    // so directory iteration order never shows.
    std::ranges::sort(paths, [](const fs::path& a, const fs::path& b) { return versionLess(b.string(), a.string()); });
    return paths;
}

/** @brief The one-word name of @p provider ("mkl", "openblas"), or empty. */
std::string_view wordOf(presets::Provider provider) {
    for (const auto& info : presets::kProviders) {
        if (info.provider == provider) { return info.word; }
    }
    return {};
}

/** @brief Whether @p p is a macOS platform. */
bool isMacos(presets::Platform p) { return p == presets::Platform::MacosArm64 || p == presets::Platform::MacosX8664; }

/** @brief Binding directories: one per word and width, set by the Python package. */
struct BindingDirs {
    LogDeferringMutex mtx;
    std::map<std::pair<std::string, int>, std::string, std::less<>> dirs;
};

/** @brief The process's binding directories, leaked so that they stay readable until exit. */
BindingDirs& bindingDirs() {
    static auto* b = new BindingDirs; // leaked: read at any time until exit
    return *b;
}

} // namespace

bool versionLess(std::string_view a, std::string_view b) noexcept {
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < a.size() && j < b.size()) {
        if (digit(a[i]) && digit(b[j])) {
            std::size_t ie = i;
            std::size_t je = j;
            while (ie < a.size() && digit(a[ie])) {
                ++ie;
            }
            while (je < b.size() && digit(b[je])) {
                ++je;
            }
            // By value: leading zeros dropped, then length, then digits.
            auto x = a.substr(i, ie - i);
            auto y = b.substr(j, je - j);
            while (x.size() > 1 && x.front() == '0') {
                x.remove_prefix(1);
            }
            while (y.size() > 1 && y.front() == '0') {
                y.remove_prefix(1);
            }
            if (x.size() != y.size()) { return x.size() < y.size(); }
            if (x != y) { return x < y; }
            i = ie;
            j = je;
        } else {
            if (a[i] != b[j]) { return static_cast<unsigned char>(a[i]) < static_cast<unsigned char>(b[j]); }
            ++i;
            ++j;
        }
    }
    if ((i < a.size()) != (j < b.size())) { return j < b.size(); }
    return a < b; // equal by value ("01" and "1"): any fixed order
}

const char* describe(LocationKind kind) noexcept {
    switch (kind) {
        case LocationKind::Env: return "vendor env var";
        case LocationKind::Dir: return "install directory";
        case LocationKind::Keg: return "Homebrew keg";
        case LocationKind::Binding: return "lib dir from the Python package";
        case LocationKind::Loader: return "loader name";
        case LocationKind::Libblasius: return "next to libblasius";
    }
    return "unknown";
}

std::string describe(const Discovered& d) { return std::string{describe(d.kind)} + " " + d.location; }

DiscoveryResult discover(presets::Provider provider, presets::Platform platform, cfg::IndexWidth width, blasius::threading threading,
                         const DiscoveryContext& ctx) {
    DiscoveryResult out;
    const auto* facts = presets::find_facts(provider, platform);
    if (facts == nullptr) { return out; }
    out.offered = true;

    const auto readEnv = [&](const char* name) -> const char* { return ctx.env ? ctx.env(name) : cfg::secure_env(name); };
    const auto word = wordOf(provider);
    const auto variant = threading == blasius::threading::serial ? facts->serial : facts->threaded;
    const auto pw = width == cfg::IndexWidth::ILP64 ? presets::Width::Ilp64 : presets::Width::Lp64;
    std::vector<const presets::Artifact*> artifacts;
    const auto n = presets::count_artifacts(provider, platform, pw, presets::ArtifactKind::Shared);
    for (std::size_t i = 0; i < n; ++i) {
        if (const auto* a = presets::find_artifact(provider, platform, pw, presets::ArtifactKind::Shared, i)) { artifacts.push_back(a); }
    }
    // An absolute install path, under the fake root when there is one.
    const auto rooted = [&](const std::string& abs) -> std::pair<fs::path, std::string> {
        return {ctx.root.empty() ? fs::path{"/"} : ctx.root, abs.substr(std::min(abs.find_first_not_of('/'), abs.size()))};
    };
    // Every artifact variant found in `dir`, each its first file pattern that matches.
    const auto findIn = [&](const fs::path& dir, LocationKind kind, const std::string& label) {
        for (const auto* art : artifacts) {
            const auto sub = substitute(art->subdir, variant);
            for (const auto pattern : art->files) {
                const auto rel = (fs::path{sub} / substitute(pattern, variant)).string();
                if (const auto files = expand(dir, rel, false); !files.empty()) {
                    out.found.push_back({.path = files.front().string(), .artifact = art, .kind = kind, .location = label});
                    break;
                }
            }
        }
        return !out.found.empty();
    };

    for (const auto& loc : facts->discovery) {
        std::vector<fs::path> dirs;
        std::string label;
        switch (loc.kind) {
            case LocationKind::Env: {
                const std::string var{loc.name};
                label = "$" + var + (loc.path.empty() ? "" : "/" + std::string{loc.path});
                const char* value = readEnv(var.c_str());
                // A relative value would search the current directory: never.
                if (value == nullptr || *value != '/') {
                    out.searched.push_back(label + (value == nullptr || *value == '\0' ? " (unset)" : " (not an absolute path)"));
                    continue;
                }
                dirs = expand(fs::path{value}, substitute(loc.path, variant), true);
                break;
            }
            case LocationKind::Dir: {
                label = substitute(loc.path, variant);
                if (label.starts_with("~/")) {
                    const char* home = readEnv("HOME");
                    if (home == nullptr || *home != '/') {
                        out.searched.push_back(label + " (HOME unset)");
                        continue;
                    }
                    dirs = expand(fs::path{home}, label.substr(2), true);
                } else {
                    const auto [base, rel] = rooted(label);
                    dirs = expand(base, rel, true);
                }
                break;
            }
            case LocationKind::Keg: {
                // Homebrew's prefix: /opt/homebrew on Apple silicon, /usr/local on Intel.
                const std::string prefix = platform == presets::Platform::MacosArm64 ? "/opt/homebrew" : "/usr/local";
                label = prefix + "/opt/" + std::string{loc.name} + "/lib";
                const auto [base, rel] = rooted(label);
                dirs = expand(base, rel, true);
                break;
            }
            case LocationKind::Binding: {
                label = std::string{describe(loc.kind)};
                const auto dir = ctx.binding ? ctx.binding(word, width) : bindingDir(word, width);
                if (!dir) {
                    out.searched.push_back(label + " (none handed in)");
                    continue;
                }
                label += " " + *dir;
                dirs = expand(fs::path{*dir}, "", true);
                break;
            }
            case LocationKind::Loader: {
                if (!ctx.loader) {
                    out.searched.emplace_back("no loader search");
                    continue;
                }
                // Every name with no glob, handed to dlopen in order: what it
                // finds is known only at load. A leaf name goes through the
                // loader's search, which on macOS includes the current
                // directory, so there only full paths are used (as for
                // lib=).
                for (const auto* art : artifacts) {
                    for (const auto pattern : art->files) {
                        auto name = substitute(pattern, variant);
                        const bool leaf = name.find('/') == std::string::npos;
                        if (hasGlob(name) || (leaf && isMacos(platform))) { continue; }
                        out.found.push_back({.path = name, .artifact = art, .kind = LocationKind::Loader, .location = name});
                    }
                }
                if (!out.found.empty()) { return out; }
                out.searched.emplace_back("no loader name usable on this platform");
                continue;
            }
            case LocationKind::Libblasius:
                // The Shipped baseline: registry.cpp finds it next to libblasius.
                continue;
        }
        for (const auto& dir : dirs) {
            if (findIn(dir, loc.kind, label)) { return out; }
        }
        out.searched.push_back(label);
    }
    return out;
}

std::optional<std::string> bindingDir(std::string_view word, cfg::IndexWidth width) {
    auto& b = bindingDirs();
    std::scoped_lock lk(b.mtx);
    const auto it = b.dirs.find(std::pair{std::string{word}, static_cast<int>(width)});
    if (it == b.dirs.end()) { return std::nullopt; }
    return it->second;
}

status setBindingDir(std::string_view word, cfg::IndexWidth width, std::optional<std::string_view> dir) {
    // Only a word whose facts take a binding location on some platform.
    bool takes = false;
    for (const auto& info : presets::kProviders) {
        if (info.word != word) { continue; }
        for (const auto& row : presets::kFacts) {
            if (row.provider != info.provider) { continue; }
            takes = takes || std::ranges::any_of(row.discovery, [](const presets::Location& l) { return l.kind == LocationKind::Binding; });
        }
    }
    if (!takes) { return status::bad_value; }
    if (dir && (dir->empty() || dir->front() != '/')) { return status::bad_value; }
    auto& b = bindingDirs();
    std::scoped_lock lk(b.mtx);
    auto key = std::pair{std::string{word}, static_cast<int>(width)};
    if (dir) {
        b.dirs.insert_or_assign(std::move(key), std::string{*dir});
    } else {
        b.dirs.erase(key);
    }
    return status::ok;
}

} // namespace blasius::providers
