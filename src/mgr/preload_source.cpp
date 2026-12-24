// SPDX-License-Identifier: Apache-2.0
/**
 * @file preload_source.cpp
 * @brief The `preload` provider source.
 *
 * See preload_source.hpp.
 */

#include "preload_source.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <system_error>

#include "build_config.hpp"
#include "consumer_scan.hpp"
#include "registry.hpp"
#include "symbol_modifer.hpp"

#ifdef __linux__
#define BLASIUS_PRELOAD_ELF 1
#include <dlfcn.h>
#include <link.h>
#elif defined(__APPLE__)
#define BLASIUS_PRELOAD_MACHO 1
#include <dlfcn.h>

#include "macho_images.hpp"
#endif

namespace blasius::detail {

namespace {

namespace cfg = blasius::config;

/** @brief The preload sources this build compiles in (BLASIUS_PRELOAD_SOURCES). */
constexpr unsigned kBuilt =
    (build::kPreloadSourceNamed ? cfg::preload_named : 0U) | (build::kPreloadSourceGlobal ? cfg::preload_global : 0U);

std::atomic<int> g_compiled_for_testing{-1};

#if defined(BLASIUS_PRELOAD_ELF) || defined(BLASIUS_PRELOAD_MACHO)

const char* widthName(cfg::IndexWidth w) { return w == cfg::IndexWidth::ILP64 ? "ilp64" : "lp64"; }

std::string fileName(std::string_view path) {
    const auto slash = path.find_last_of('/');
    return std::string{slash == std::string_view::npos ? path : path.substr(slash + 1)};
}

/** @brief The names that may sit on one line of LD_PRELOAD (or DYLD_INSERT_LIBRARIES). */
std::vector<std::string> preloadEntries() {
#ifdef BLASIUS_PRELOAD_MACHO
    // dyld separates DYLD_INSERT_LIBRARIES with ':'.
    const char* list = config::secure_env("DYLD_INSERT_LIBRARIES");
    constexpr std::string_view kSeparators = ":";
#else
    // ld.so(8): LD_PRELOAD entries are separated by spaces or colons.
    const char* list = config::secure_env("LD_PRELOAD");
    constexpr std::string_view kSeparators = ": \t";
#endif
    std::vector<std::string> out;
    if (list == nullptr) { return out; }
    const std::string_view text{list};
    std::size_t begin = 0;
    while (begin <= text.size()) {
        const auto end = text.find_first_of(kSeparators, begin);
        const auto entry = text.substr(begin, end == std::string_view::npos ? std::string_view::npos : end - begin);
        if (!entry.empty()) { out.emplace_back(entry); }
        if (end == std::string_view::npos) { break; }
        begin = end + 1;
    }
    return out;
}

/** @brief One loaded object. */
struct Object {
    std::string path;               /**< as the loader names it */
    const void* id{nullptr};        /**< link_map (ELF) or image header (Mach-O) */
    std::vector<std::string> names; /**< file names a preset may list: its own, its soname, its real file's */
    bool main_program{false};
};

/** @brief Add a name an object answers to (its path, file name or soname). */
void addName(Object& o, std::string name) {
    if (!name.empty() && std::ranges::find(o.names, name) == o.names.end()) { o.names.push_back(std::move(name)); }
}

/** @brief Add the object's resolved real path as a name too. */
void addRealName(Object& o) {
    std::error_code ec;
    if (!o.path.empty()) {
        if (const auto real = std::filesystem::canonical(o.path, ec); !ec) { addName(o, real.filename().string()); }
    }
}

#endif

#ifdef BLASIUS_PRELOAD_ELF

/** @brief An Object from a loader `link_map` entry. */
Object fromLinkMap(const link_map* lm) {
    Object o;
    o.id = lm;
    o.path = lm->l_name != nullptr ? lm->l_name : "";
    o.main_program = o.path.empty();
    addName(o, fileName(o.path));
    // DT_SONAME, as the dynamic section gives it. The loader relocates its
    // pointers in place on the ELF platforms BLASius runs on; an unrelocated
    // one is an offset from the load address.
    const ElfW(Dyn)* dyn = lm->l_ld;
    const auto base = static_cast<ElfW(Addr)>(lm->l_addr);
    const auto ptr = [base](ElfW(Addr) p) { return p < base ? p + base : p; };
    const char* strtab = nullptr;
    std::optional<ElfW(Addr)> soname;
    for (const ElfW(Dyn)* e = dyn; e != nullptr && e->d_tag != DT_NULL; ++e) {
        if (e->d_tag == DT_STRTAB) {
            // NOLINTNEXTLINE(performance-no-int-to-ptr): the dynamic section holds addresses as integers
            strtab = reinterpret_cast<const char*>(ptr(e->d_un.d_ptr));
        }
        if (e->d_tag == DT_SONAME) { soname = e->d_un.d_val; }
    }
    if (strtab != nullptr && soname) { addName(o, strtab + *soname); }
    addRealName(o);
    return o;
}

std::optional<Object> objectOfAddress(const void* address) {
    Dl_info info{};
    link_map* lm = nullptr;
    if (dladdr1(address, &info, reinterpret_cast<void**>(&lm), RTLD_DL_LINKMAP) == 0 || lm == nullptr) { return std::nullopt; }
    return fromLinkMap(lm);
}

std::optional<Object> objectOfHandle(void* handle) {
    link_map* lm = nullptr;
    if (dlinfo(handle, RTLD_DI_LINKMAP, static_cast<void*>(&lm)) != 0 || lm == nullptr) { return std::nullopt; }
    return fromLinkMap(lm);
}

const void* selfId() {
    static const void* const self = [] {
        const auto o = objectOfAddress(reinterpret_cast<const void*>(&compiledPreloadSources));
        return o ? o->id : nullptr;
    }();
    return self;
}

#elif defined(BLASIUS_PRELOAD_MACHO)

// Under a two-level namespace a preloaded image is reached by handle; the image a
// definition lives in is its dladdr base, which is the image's header.

std::optional<Object> objectOfAddress(const void* address) {
    Dl_info info{};
    if (dladdr(address, &info) == 0 || info.dli_fbase == nullptr) { return std::nullopt; }
    Object o;
    o.id = info.dli_fbase;
    o.path = info.dli_fname != nullptr ? info.dli_fname : "";
    addName(o, fileName(o.path));
    addRealName(o);
    return o;
}

std::optional<Object> objectOfHandle(void* handle) {
    const auto image = isolation::image_of_handle(handle);
    if (!image) { return std::nullopt; }
    Object o;
    o.id = image->header;
    o.path = image->path;
    addName(o, fileName(o.path));
    addRealName(o);
    return o;
}

const void* selfId() {
    static const void* const self = [] {
        const auto o = objectOfAddress(reinterpret_cast<const void*>(&compiledPreloadSources));
        return o ? o->id : nullptr;
    }();
    return self;
}

#endif

#if defined(BLASIUS_PRELOAD_ELF) || defined(BLASIUS_PRELOAD_MACHO)

/** @brief A handle held for the length of one look, closed after it. */
class Handle {
  public:
    /**
     * @brief Own a `dlopen` handle.
     * @param h The handle; may be null.
     */
    explicit Handle(void* h) : h_(h) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&&) = delete;
    Handle& operator=(Handle&&) = delete;
    /** @brief Close the handle. */
    ~Handle() {
        if (h_ != nullptr) { dlclose(h_); }
    }
    [[nodiscard]] void* get() const { return h_; }

  private:
    void* h_;
};

/**
 * @brief Whether `symbol` is defined in `o` itself (not only in its dependencies), looked up
 *        through `handle`.
 */
bool definedIn(void* handle, const Object& o, const std::string& symbol) {
    const void* address = dlsym(handle, symbol.c_str());
    if (address == nullptr) { return false; }
    const auto at = objectOfAddress(address);
    return at && at->id == o.id;
}

/** @brief The name every drop-in library defines, whatever its file is called (src/compat/dropin.c). */
constexpr const char* kDropinMark = "blasius_dropin_library";

/** @brief Whether `o` is a drop-in library. `libblas.so.3` can be one or a real provider, so its names don't say. */
bool isDropin(const Object& o) {
    if (o.path.empty()) { return false; }
    const Handle h{dlopen(o.path.c_str(), RTLD_LAZY | RTLD_NOLOAD)};
    return h.get() != nullptr && definedIn(h.get(), o, kDropinMark);
}

/**
 * @brief BLASius's own objects: the one holding this code, its libraries by file name or soname
 *        (the Consumer scan's rule), and the drop-in libraries by their mark.
 */
bool ownedByBlasius(const Object& o) {
    if (o.id != nullptr && o.id == selfId()) { return true; }
    return std::ranges::any_of(o.names, [](const std::string& n) { return isBlasiusLibraryName(n); }) || isDropin(o);
}

constexpr std::string_view kCProbes[] = {"cblas_ddot", "cblas_dgemm", "cblas_daxpy", "LAPACKE_dgesv", "LAPACKE_dgetrf"};
constexpr std::string_view kFortranProbes[] = {"dgemm", "dgetrf"};

/** @brief Whether `o` defines a dense name under `c`'s Symbol mangling. */
bool definesDense(void* handle, const Object& o, const cfg::ProviderConfig& c) {
    for (const auto name : kCProbes) {
        if (definedIn(handle, o, mangleSymbol(name, c))) { return true; }
    }
    const auto fortran = cfg::fortranMangling(c);
    return std::ranges::any_of(kFortranProbes, [&](std::string_view name) { return definedIn(handle, o, fortran.mangle(name)); });
}

/**
 * @brief The shared artifacts of this platform's presets that list one of `o`'s file names, at
 *        `width` (any width when nullopt).
 */
std::vector<const presets::Artifact*> artifactsOf(const Object& o, std::optional<presets::Width> width) {
    std::vector<const presets::Artifact*> out;
    const auto platform = cfg::hostPlatform();
    if (!platform) { return out; }
    for (const auto& art : presets::kArtifacts) {
        if (art.platform != *platform || art.kind != presets::ArtifactKind::Shared) { continue; }
        if (width && art.width != *width) { continue; }
        const bool listed = std::ranges::any_of(art.files, [&](std::string_view file) {
            return std::ranges::any_of(o.names, [&](const std::string& n) { return n == file; });
        });
        if (listed) { out.push_back(&art); }
    }
    return out;
}

presets::Width presetWidth(cfg::IndexWidth w) { return w == cfg::IndexWidth::ILP64 ? presets::Width::Ilp64 : presets::Width::Lp64; }

std::string_view presetWord(presets::Provider p) {
    for (const auto& info : presets::kProviders) {
        if (info.provider == p) { return info.word; }
    }
    return {};
}

/** @brief A C Symbol mangling a `global` lookup probes with. */
struct CMangling {
    std::string prefix;
    std::string suffix;
    friend bool operator==(const CMangling&, const CMangling&) = default;
};

enum class Verdict : std::uint8_t { Yield, Skip, Refuse };

/** @brief What a source found for a width: the object picked, or why none was. */
struct Evaluation {
    Verdict verdict{Verdict::Skip};
    cfg::ProviderConfig provider{};
    std::string why;
};

/**
 * @brief What the source makes of object `o` (reached through `handle`) at `width`.
 *
 * `probed`: the C mangling a `global` lookup found it under; the object must serve the width under
 * that mangling.
 */
Evaluation evaluate(const cfg::provider_choice& choice, const Object& o, void* handle, cfg::IndexWidth width,
                    const std::optional<CMangling>& probed) {
    const auto skip = [&](const std::string& why) {
        return Evaluation{.verdict = Verdict::Skip, .provider = {}, .why = "'" + o.path + "': " + why};
    };
    if (o.main_program) { return skip("the main program"); }
    if (ownedByBlasius(o)) { return skip("BLASius's own"); }
    const auto& stated = choice.stated;
    if (stated.path && !sameObjectPath(*stated.path, o.path)) { return skip("not " + *stated.path); }
    if (stated.lib && std::ranges::none_of(o.names, [&](const std::string& n) { return n == *stated.lib; })) {
        return skip("not " + *stated.lib);
    }
    const auto matches = [&](const cfg::ProviderConfig& c) {
        return !probed || (c.prefix == probed->prefix && c.suffix == probed->suffix);
    };

    // A preset recognises it: width and mangling from the preset (a stated
    // mangling over the artifact's), for each artifact at this width in turn.
    auto any = artifactsOf(o, std::nullopt);
    if (choice.preset) {
        std::erase_if(any, [&](const presets::Artifact* a) { return a->provider != *choice.preset; });
        if (any.empty()) { return skip("not a '" + std::string{presetWord(*choice.preset)} + "' object"); }
    }
    for (const auto* art : any) {
        if (art->width != presetWidth(width)) { continue; }
        auto c = providers::candidateFor(choice, width, o.path, art->provider, &art->mangling);
        if (!matches(c) || !definesDense(handle, o, c)) { continue; }
        c.preloaded = true;
        return {.verdict = Verdict::Yield, .provider = std::move(c), .why = {}};
    }
    if (!any.empty()) {
        return skip("a '" + std::string{presetWord(any.front()->provider)} + "' object with no " + widthName(width) + " names it defines");
    }

    // No preset recognises it: only the stated mangling (plain names
    // otherwise) and only at a stated width.
    auto c = providers::candidateFor(choice, width, o.path, std::nullopt, nullptr);
    if (!matches(c) || !definesDense(handle, o, c)) { return skip("defines no dense name"); }
    if (!choice.width_stated) {
        return {
            .verdict = Verdict::Refuse,
            .provider = {},
            .why = std::string{"no preset recognises preloaded '"} + o.path +
                "' and no width is configured for it, so it is not taken as " + widthName(width) +
                "; select the source for that one width (dense." + widthName(width) + ".provider = preload)",
        };
    }
    c.preloaded = true;
    return {.verdict = Verdict::Yield, .provider = std::move(c), .why = {}};
}

/** @brief One source's answer: a provider, a refusal, or the objects it passed over. */
struct SourceResult {
    Verdict verdict{Verdict::Skip};
    cfg::ProviderConfig provider{};
    std::string why;
};

void note(std::string& looked, const std::string& why) { looked += (looked.empty() ? "" : "; ") + why; }

/** @brief The `named` source: the first preloaded object (`LD_PRELOAD` order) that defines dense names. */
SourceResult fromNamed(const cfg::provider_choice& choice, cfg::IndexWidth width) {
    SourceResult r;
    for (const auto& entry : preloadEntries()) {
        const Handle h{dlopen(entry.c_str(), RTLD_LAZY | RTLD_NOLOAD)};
        if (h.get() == nullptr) {
            note(r.why, "'" + entry + "': not loaded");
            continue;
        }
        const auto o = objectOfHandle(h.get());
        if (!o) { continue; }
        auto e = evaluate(choice, *o, h.get(), width, std::nullopt);
        if (e.verdict != Verdict::Skip) { return {.verdict = e.verdict, .provider = std::move(e.provider), .why = std::move(e.why)}; }
        note(r.why, e.why);
    }
    if (r.why.empty()) { r.why = "nothing is preloaded"; }
    return r;
}

/**
 * @brief The C manglings a `global` lookup tries at `width`: the stated one, else plain names and
 *        each preset's for this platform, in table order.
 */
std::vector<CMangling> globalManglings(const cfg::provider_choice& choice, cfg::IndexWidth width) {
    const auto& stated = choice.stated;
    if (stated.prefix || stated.suffix) {
        return {
            CMangling{.prefix = stated.prefix.value_or(""), .suffix = stated.suffix.value_or("")},
        };
    }
    std::vector<CMangling> out{CMangling{}};
    const auto platform = cfg::hostPlatform();
    if (!platform) { return out; }
    for (const auto& art : presets::kArtifacts) {
        if (art.platform != *platform || art.kind != presets::ArtifactKind::Shared || art.width != presetWidth(width)) { continue; }
        if (choice.preset && art.provider != *choice.preset) { continue; }
        CMangling m{.prefix = std::string{art.mangling.c_prefix}, .suffix = std::string{art.mangling.c_suffix}};
        if (std::ranges::find(out, m) == out.end()) { out.push_back(std::move(m)); }
    }
    return out;
}

/** @brief The `global` source: `dlsym(RTLD_DEFAULT)`, skipping BLASius's own objects. */
SourceResult fromGlobal(const cfg::provider_choice& choice, cfg::IndexWidth width) {
    SourceResult r;
    for (const auto& m : globalManglings(choice, width)) {
        cfg::ProviderConfig probe{};
        probe.prefix = m.prefix;
        probe.suffix = m.suffix;
        std::optional<Object> o;
        for (const auto name : kCProbes) {
            if (const void* address = dlsym(RTLD_DEFAULT, mangleSymbol(name, probe).c_str()); address != nullptr) {
                o = objectOfAddress(address);
                break;
            }
        }
        if (!o) { continue; }
        if (o->main_program || ownedByBlasius(*o)) {
            note(r.why,
                 "'" + mangleSymbol("cblas_ddot", probe) + "' resolves to " +
                     (o->main_program ? "the main program" : "BLASius's own '" + o->path + "'"));
            continue;
        }
        const Handle h{dlopen(o->path.c_str(), RTLD_LAZY | RTLD_NOLOAD)};
        if (h.get() == nullptr) { continue; }
        auto e = evaluate(choice, *o, h.get(), width, m);
        if (e.verdict != Verdict::Skip) { return {.verdict = e.verdict, .provider = std::move(e.provider), .why = std::move(e.why)}; }
        note(r.why, e.why);
    }
    if (r.why.empty()) { r.why = "no dense name in global scope"; }
    return r;
}

/** @brief Whether preloaded `o` defines a dense name under any of `manglings`. */
bool definesAny(void* handle, const Object& o, const std::vector<CMangling>& manglings) {
    return std::ranges::any_of(manglings, [&](const CMangling& m) {
        cfg::ProviderConfig c{};
        c.prefix = m.prefix;
        c.suffix = m.suffix;
        return definesDense(handle, o, c);
    });
}

/** @brief Calls `f(object, handle)` for each preloaded object other than BLASius's own. */
template <class F>
void forEachPreload(F&& f) {
    for (const auto& entry : preloadEntries()) {
        const Handle h{dlopen(entry.c_str(), RTLD_LAZY | RTLD_NOLOAD)};
        if (h.get() == nullptr) { continue; }
        const auto o = objectOfHandle(h.get());
        if (!o || o->main_program || ownedByBlasius(*o)) { continue; }
        f(*o, h.get());
    }
}

#endif

} // namespace

unsigned compiledPreloadSources() {
    const int forced = g_compiled_for_testing.load(std::memory_order_relaxed);
    return forced >= 0 ? static_cast<unsigned>(forced) : kBuilt;
}

void setCompiledPreloadSourcesForTesting(int mask) { g_compiled_for_testing.store(mask, std::memory_order_relaxed); }

std::string preloadText(unsigned flags) {
    std::string t;
    if ((flags & cfg::preload_named) != 0) { t += "named"; }
    if ((flags & cfg::preload_global) != 0) { t += t.empty() ? "global" : ",global"; }
    return t.empty() ? "none" : t;
}

std::string uncompiledPreloadNote(unsigned flags) {
    const unsigned compiled = compiledPreloadSources();
    const unsigned missing = flags & ~compiled;
    if (missing == 0) { return {}; }
    std::string built = preloadText(compiled);
    std::ranges::replace(built, ',', ';');
    return "preload = " + preloadText(flags) + " asks for the '" + preloadText(missing) +
        "' source, which this build did not compile in (BLASIUS_PRELOAD_SOURCES=" + (compiled == 0 ? std::string{} : built) +
        "); rebuild with it listed in BLASIUS_PRELOAD_SOURCES";
}

bool selectsPreload(const config::provider_choice& choice) {
    if (choice.from_default_search) { return false; }
    const auto& s = choice.stated;
    return (s.name && *s.name == "preload") || s.binding == blasius::binding::preload;
}

PreloadPick pickPreload(const config::provider_choice& choice, config::IndexWidth width, unsigned flags) {
    const auto& stated = choice.stated;
    const auto invalid = [](std::string why) {
        return PreloadPick{.status = Status::InvalidConfig, .provider = {}, .detail = std::move(why)};
    };
    if (stated.name && *stated.name == "preload" && stated.binding != blasius::binding::unset &&
        stated.binding != blasius::binding::preload) {
        return invalid("the provider word 'preload' takes no other binding");
    }
    if (stated.name && *stated.name != "preload" && !choice.preset) {
        return invalid("binding=preload with '" + *stated.name + "', which names no preset");
    }
    const unsigned on = flags & compiledPreloadSources();
    if (on == 0) {
        if (const auto missing = uncompiledPreloadNote(flags); !missing.empty()) { return invalid(missing); }
        return invalid("the preload source is off (preload = none)");
    }
#if defined(BLASIUS_PRELOAD_ELF) || defined(BLASIUS_PRELOAD_MACHO)
    std::string looked;
    for (const unsigned source : {cfg::preload_named, cfg::preload_global}) {
        if ((on & source) == 0) { continue; }
#ifdef BLASIUS_PRELOAD_MACHO
        // `global` is refused at configure time on Apple.
        if (source == cfg::preload_global) { continue; }
#endif
        auto r = source == cfg::preload_named ? fromNamed(choice, width) : fromGlobal(choice, width);
        if (r.verdict == Verdict::Yield) { return {.status = Status::Ok, .provider = std::move(r.provider), .detail = {}}; }
        if (r.verdict == Verdict::Refuse) { return invalid(std::move(r.why)); }
        looked += (looked.empty() ? "" : "; ") + preloadText(source) + ": " + r.why;
    }
    return {
        .status = Status::LibraryNotFound,
        .provider = {},
        .detail = std::string{"no preloaded object serves "} + widthName(width) + " (preload = " + preloadText(flags) + "; " + looked + ")",
    };
#else
    (void)width;
    return {.status = Status::Unsupported, .provider = {}, .detail = "the preload source is not available on this platform"};
#endif
}

std::vector<std::string> preloadsDefiningDenseNames() {
    std::vector<std::string> out;
#if defined(BLASIUS_PRELOAD_ELF) || defined(BLASIUS_PRELOAD_MACHO)
    forEachPreload([&](const Object& o, void* handle) {
        std::vector<CMangling> manglings{
            CMangling{},
            CMangling{.prefix = "", .suffix = "_64"},
            CMangling{.prefix = "", .suffix = "64_"},
        };
        for (const auto* art : artifactsOf(o, std::nullopt)) {
            CMangling m{.prefix = std::string{art->mangling.c_prefix}, .suffix = std::string{art->mangling.c_suffix}};
            if (std::ranges::find(manglings, m) == manglings.end()) { manglings.push_back(std::move(m)); }
        }
        if (definesAny(handle, o, manglings)) { out.push_back(o.path); }
    });
#endif
    return out;
}

bool unprefixedProviderPreloaded() {
    bool found = false;
#if defined(BLASIUS_PRELOAD_ELF) || defined(BLASIUS_PRELOAD_MACHO)
    forEachPreload([&](const Object& o, void* handle) {
        found = found ||
            definesAny(handle, o,
                       {
                           CMangling{},
                           CMangling{.prefix = "", .suffix = "_64"},
        });
    });
#endif
    return found;
}

bool definedByBlasius([[maybe_unused]] const void* address) {
#if defined(BLASIUS_PRELOAD_ELF) || defined(BLASIUS_PRELOAD_MACHO)
    const auto o = objectOfAddress(address);
    return o && ownedByBlasius(*o);
#else
    return false;
#endif
}

std::string dropinLibraryIn([[maybe_unused]] void* handle) {
#if defined(BLASIUS_PRELOAD_ELF) || defined(BLASIUS_PRELOAD_MACHO)
    if (const void* mark = handle != nullptr ? dlsym(handle, kDropinMark) : nullptr; mark != nullptr) {
        const auto o = objectOfAddress(mark);
        return o ? o->path : std::string{kDropinMark};
    }
#endif
    return {};
}

/** @brief Whether two paths name the same object file. */
bool sameObjectPath(const std::string& a, const std::string& b) {
    if (a == b) { return true; }
    std::error_code ea;
    std::error_code eb;
    const auto ca = std::filesystem::weakly_canonical(a, ea);
    const auto cb = std::filesystem::weakly_canonical(b, eb);
    return !ea && !eb && ca == cb;
}

} // namespace blasius::detail
