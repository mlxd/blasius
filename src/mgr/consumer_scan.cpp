// SPDX-License-Identifier: Apache-2.0
/**
 * @file consumer_scan.cpp
 * @brief The read-only Consumer scan (consumer_scan.hpp).
 *
 * The ELF path follows the read-only half of the exported-names
 * study's prototype scanner (docs/findings/exported-names.md), without its rewriting: it reads
 * relocation slots and dynamic sections in place and writes nothing.
 */

#include "consumer_scan.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <compare>
#include <mutex>
#include <new>
#include <string_view>
#include <tuple>

#include "logging.hpp"
#include "preload_source.hpp"
#include "routine_index.hpp"

#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
#define BLASIUS_SCAN_ELF 1
#include <climits>
#include <cstddef>
#include <dlfcn.h>
#include <elf.h>
#include <functional>
#include <link.h>
#include <unistd.h>
#include <unordered_map>
#include <utility>
#elif defined(__APPLE__)
#define BLASIUS_SCAN_MACHO 1
#include <cstring>
#include <dlfcn.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <span>

#include "macho_images.hpp"
#endif

namespace blasius::detail {
namespace {

/**
 * @brief One standard-name reference of a Consumer bound outside BLASius.
 *
 * Objects are indices into Collector::paths.
 */
struct Found {
    std::uint32_t consumer{0};
    std::uint32_t object{0};
    std::uint32_t width{0}; /**< slotIndex(): 0 LP64, 1 ILP64 */
    std::uint32_t routine{0};

    friend bool operator==(const Found&, const Found&) = default;
    friend auto operator<=>(const Found&, const Found&) = default;
};

/** @brief What one platform scan gathers, and what it is asked for. */
struct Collector {
    bool all_modules{false}; /**< bypassesOfAllModules(): every object, every spelling (ELF only) */
    std::vector<std::string> paths;
    std::vector<Found> found;
};

using Result = std::array<std::vector<BypassEntry>, 2>;

/** @brief A standard CBLAS or LAPACKE name: its routine and width (`_64` is ILP64). */
[[maybe_unused]] bool classify(std::string_view name, std::uint32_t& width, std::uint32_t& routine) {
    if (!name.starts_with("cblas_") && !name.starts_with("LAPACKE_")) { return false; }
    width = 0;
    if (name.ends_with("_64")) {
        name.remove_suffix(3);
        width = 1;
    }
    const auto r = findDenseRoutine(name);
    if (!r) { return false; }
    routine = static_cast<std::uint32_t>(*r);
    return true;
}

/**
 * @brief A BLASius library, by file name: `libblasius`, `libblasius_override` or a drop-in library,
 *        any version or extension (`libblasius.so.0.1`, `libblasius.0.dylib`).
 *
 * The Shipped baseline libraries (`libblasius_openblas_*`) are providers.
 */
[[maybe_unused]] bool isBlasiusLibrary(std::string_view path) {
    if (const auto slash = path.find_last_of('/'); slash != std::string_view::npos) { path.remove_prefix(slash + 1); }
    constexpr auto kStems =
        std::to_array<std::string_view>({"libblasius", "libblasius_override", "libblasius_scipy_lp64", "libblasius_scipy_ilp64"});
    return std::ranges::any_of(
        kStems, [path](std::string_view stem) { return path.starts_with(stem) && path.size() > stem.size() && path[stem.size()] == '.'; });
}

/**
 * @brief The per-width Bypass lists from what a scan found: one entry per (Consumer, object),
 *        counting distinct routines, sorted by Consumer then object.
 */
Result summarise(Collector& c) {
    std::ranges::sort(c.found);
    c.found.erase(std::ranges::unique(c.found).begin(), c.found.end());
    Result out;
    for (std::size_t i = 0; i < c.found.size();) {
        const Found& f = c.found[i];
        std::size_t j = i;
        while (j < c.found.size() && c.found[j].width == f.width && c.found[j].consumer == f.consumer && c.found[j].object == f.object) {
            ++j;
        }
        out[f.width].push_back({.consumer = c.paths[f.consumer], .object = c.paths[f.object], .routines = j - i});
        i = j;
    }
    for (auto& list : out) {
        std::ranges::sort(list, [](const BypassEntry& a, const BypassEntry& b) {
            return std::tie(a.consumer, a.object) < std::tie(b.consumer, b.object);
        });
    }
    return out;
}

/**
 * @brief What changes when an object is loaded or unloaded.
 *
 * `known` false: the platform can't tell, so every request rescans.
 */
struct Generation {
    std::uint64_t a{0};
    std::uint64_t b{0};
    bool known{false};

    friend bool operator==(const Generation&, const Generation&) = default;
};

#if BLASIUS_SCAN_ELF

using Addr = ElfW(Addr);
using Dyn = ElfW(Dyn);
using Rela = ElfW(Rela);
using Sym = ElfW(Sym);

/**
 * @brief The dynamic section and relocations give addresses as integers; this is the scan's one
 *        integer-to-pointer conversion.
 */
template <typename T>
T* at(Addr a) noexcept {
    return reinterpret_cast<T*>(a); // NOLINT(performance-no-int-to-ptr): ELF structures hold addresses as integers
}

#ifdef __x86_64__
constexpr unsigned kJumpSlot = R_X86_64_JUMP_SLOT;
constexpr unsigned kGlobDat = R_X86_64_GLOB_DAT;
constexpr unsigned kAbs64 = R_X86_64_64;
#else
constexpr unsigned kJumpSlot = R_AARCH64_JUMP_SLOT;
constexpr unsigned kGlobDat = R_AARCH64_GLOB_DAT;
constexpr unsigned kAbs64 = R_AARCH64_ABS64;
#endif

/** @brief Set in the routine number of a name that is in none of BLASius's tables, and in no other. */
constexpr std::uint32_t kUnknownRoutine = 1U << 31U;

/** @brief What a symbol name is to bypassesOfAllModules(). */
struct Spelling {
    std::uint32_t width{0};
    std::uint32_t routine{0}; /**< a number for the name: C names, then Fortran ones, then unknown ones */
    bool known{false};        /**< a name of BLASius's own tables */
};

/**
 * @brief A BLAS or LAPACK name in any spelling a program may ask for: C (`cblas_dgemm`) or Fortran
 *        (`dgemm_`), with the suffix `_64` or `64_` for 64-bit integers, plain or after `scipy_`.
 *
 * Any other name after `scipy_` is returned with `known` false, except OpenBLAS's own controls
 * (`scipy_openblas_*`), which are no BLAS call.
 */
std::optional<Spelling> classifyAnySpelling(std::string_view name) {
    static const auto fortran = [] {
        std::unordered_map<std::string_view, std::uint32_t> m;
        m.reserve(kFortranRoutineCount);
        for (std::size_t i = 0; i < kFortranRoutineCount; ++i) {
            m.emplace(kFortranRoutines[i].name, static_cast<std::uint32_t>(kDenseRoutineCount + i));
        }
        return m;
    }();
    constexpr std::string_view kWheelPrefix = "scipy_";
    const bool wheel = name.starts_with(kWheelPrefix);
    if (wheel) { name.remove_prefix(kWheelPrefix.size()); }
    const bool c_name = name.starts_with("cblas_") || name.starts_with("LAPACKE_");
    Spelling s;
    if (name.ends_with("64_") || (c_name && name.ends_with("_64"))) {
        name.remove_suffix(3);
        s.width = 1;
    }
    if (c_name) {
        if (const auto r = findDenseRoutine(name)) {
            s.routine = static_cast<std::uint32_t>(*r);
            s.known = true;
        }
    } else if (name.ends_with('_')) {
        if (const auto it = fortran.find(name.substr(0, name.size() - 1)); it != fortran.end()) {
            s.routine = it->second;
            s.known = true;
        }
    }
    if (s.known) { return s; }
    if (!wheel || name.starts_with("openblas_")) { return std::nullopt; }
    s.routine = kUnknownRoutine | static_cast<std::uint32_t>(std::hash<std::string_view>{}(name));
    return s;
}

/** @brief `dl_iterate_phdr` callback for currentGeneration(). */
int readGeneration(dl_phdr_info* info, std::size_t size, void* data) {
    auto* g = static_cast<Generation*>(data);
    if (size >= offsetof(dl_phdr_info, dlpi_subs) + sizeof(info->dlpi_subs)) {
        g->a = info->dlpi_adds;
        g->b = info->dlpi_subs;
        g->known = true;
    }
    return 1; // the counters are process-wide: one object is enough
}

/**
 * @brief The loader's current generation: it changes whenever an object is loaded or unloaded, so a cached scan knows when to rescan.
 */
Generation currentGeneration() {
    Generation g;
    dl_iterate_phdr(&readGeneration, &g);
    return g;
}

/** @brief One loaded object: what the classification of a bound address needs. */
struct Object {
    Addr base{0}; /**< dlpi_addr */
    Addr lo{0};   /**< lowest PT_LOAD byte */
    Addr hi{0};   /**< one past the highest */
    bool blasius{false};
    bool asked{false};      /**< definedByBlasius() was asked: `blasius` holds for a drop-in library too */
    bool named{false};      /**< `path` was copied */
    std::size_t defines{0}; /**< BLAS and LAPACK names it exports; only for bypassesOfAllModules() */
    std::string path;       /**< dlpi_name; only for Consumers and reported objects */
};

/**
 * @brief A Consumer's standard-name reference, read while the Consumer was held mapped: where its
 *        slot points, or (lazy) the name to ask the loader about.
 */
struct Reference {
    std::uint32_t consumer;
    std::uint32_t width;
    std::uint32_t routine;
    bool known;       /**< false: counts only when a provider serves it */
    Addr bound;       /**< 0 for a lazy slot not bound yet */
    std::string name; /**< set for a lazy slot only */
};

/**
 * @brief What the dl_iterate_phdr passes gather.
 *
 * Another object's memory, its loader-owned name included, is read only inside a callback: the
 * loader holds its list lock there, so a concurrent dlclose can neither unmap the object nor free
 * its name. Outside the callbacks only copies are used. Names are copied only for the objects that
 * need one: Consumers (for a lazy slot's lookup) in the first pass, reported objects in the second.
 */
struct Gather {
    Addr self{0}; /**< an address inside the object holding this code */
    bool all_modules{false};
    std::vector<Object> objects;
    std::vector<Reference> refs;
    bool failed{false};
};

/**
 * @brief An object's dynamic section, read in place. glibc stores relocated pointers there; an
 *        unrelocated (below-base) one, as in the vDSO, is relocated here.
 */
struct DynInfo {
    const Sym* symtab{nullptr};
    const char* strtab{nullptr};
    const Rela* tables[2]{nullptr, nullptr}; /**< DT_JMPREL (when RELA), DT_RELA */
    std::size_t counts[2]{0, 0};
    const std::uint32_t* sysv_hash{nullptr};
    const std::uint32_t* gnu_hash{nullptr};
    const char* soname{nullptr};
    bool needs_blasius{false}; /**< a DT_NEEDED names a BLASius library */
};

/** @brief Read one object's dynamic section in place: what the scan needs to resolve its relocations. */
DynInfo readDynamic(const Dyn* dyn, Addr base) {
    DynInfo d;
    if (dyn == nullptr) { return d; }
    const auto ptr = [base](Addr p) { return p < base ? p + base : p; };
    std::size_t plt_size = 0;
    std::size_t rela_size = 0;
    bool plt_rela = true;
    Addr soname = 0;
    bool have_soname = false;
    for (const Dyn* e = dyn; e->d_tag != DT_NULL; ++e) {
        switch (e->d_tag) {
            case DT_SYMTAB: d.symtab = at<const Sym>(ptr(e->d_un.d_ptr)); break;
            case DT_STRTAB: d.strtab = at<const char>(ptr(e->d_un.d_ptr)); break;
            case DT_JMPREL: d.tables[0] = at<const Rela>(ptr(e->d_un.d_ptr)); break;
            case DT_PLTRELSZ: plt_size = e->d_un.d_val; break;
            case DT_PLTREL: plt_rela = e->d_un.d_val == DT_RELA; break;
            case DT_RELA: d.tables[1] = at<const Rela>(ptr(e->d_un.d_ptr)); break;
            case DT_RELASZ: rela_size = e->d_un.d_val; break;
            case DT_HASH: d.sysv_hash = at<const std::uint32_t>(ptr(e->d_un.d_ptr)); break;
            case DT_GNU_HASH: d.gnu_hash = at<const std::uint32_t>(ptr(e->d_un.d_ptr)); break;
            case DT_SONAME:
                soname = e->d_un.d_val;
                have_soname = true;
                break;
            default: break;
        }
    }
    if (d.strtab == nullptr) { return d; }
    d.counts[0] = d.tables[0] != nullptr && plt_rela ? plt_size / sizeof(Rela) : 0;
    d.counts[1] = d.tables[1] != nullptr ? rela_size / sizeof(Rela) : 0;
    if (have_soname) { d.soname = d.strtab + soname; }
    for (const Dyn* e = dyn; e->d_tag != DT_NULL; ++e) {
        if (e->d_tag == DT_NEEDED && isBlasiusLibrary(d.strtab + e->d_un.d_val)) { d.needs_blasius = true; }
    }
    return d;
}

/** @brief The length of an object's dynamic symbol table, which only its hash tables tell. */
std::size_t symbolCount(const DynInfo& d) {
    if (d.sysv_hash != nullptr) { return d.sysv_hash[1]; } // nchain
    if (d.gnu_hash == nullptr) { return 0; }
    // Header (buckets, first hashed symbol, bloom words, shift), bloom filter, buckets, chains.
    const std::uint32_t n_buckets = d.gnu_hash[0];
    const std::uint32_t first = d.gnu_hash[1];
    const std::uint32_t* buckets = d.gnu_hash + 4 + (d.gnu_hash[2] * (sizeof(Addr) / sizeof(std::uint32_t)));
    const std::uint32_t* chains = buckets + n_buckets;
    std::uint32_t last = 0;
    for (std::uint32_t b = 0; b < n_buckets; ++b) {
        last = std::max(last, buckets[b]);
    }
    if (last < first) { return first; } // nothing hashed: no definitions
    // The low bit ends a chain.
    while ((chains[last - first] & 1U) == 0) {
        ++last;
    }
    return std::size_t{last} + 1;
}

/** @brief How many BLAS and LAPACK names, in any spelling, an object exports. */
std::size_t countDefinitions(const DynInfo& d) {
    std::size_t n = 0;
    const std::size_t end = symbolCount(d);
    for (std::size_t i = 1; i < end; ++i) {
        const Sym& s = d.symtab[i];
        if (s.st_shndx == SHN_UNDEF) { continue; }
        const auto spelling = classifyAnySpelling(d.strtab + s.st_name);
        if (spelling && spelling->known) { ++n; }
    }
    return n;
}

/** @brief The name, if the scan looks for it: every spelling with `all_modules`, else the standard C names. */
std::optional<Spelling> wanted(std::string_view name, bool all_modules) {
    if (all_modules) { return classifyAnySpelling(name); }
    Spelling s{.known = true};
    return classify(name, s.width, s.routine) ? std::optional{s} : std::nullopt;
}

/**
 * @brief The references of Consumer `c` (mapped at `base`, spanning [lo, hi)) to the names the scan
 *        wants, appended to `out`.
 */
void readReferences(const DynInfo& d, Addr base, Addr lo, Addr hi, std::uint32_t c, bool all_modules, std::vector<Reference>& out) {
    for (int t = 0; t < 2; ++t) {
        for (std::size_t k = 0; k < d.counts[t]; ++k) {
            const Rela& r = d.tables[t][k];
            const auto type = static_cast<unsigned>(ELF64_R_TYPE(r.r_info));
            const auto si = static_cast<std::uint32_t>(ELF64_R_SYM(r.r_info));
            if (si == 0 || (type != kJumpSlot && type != kGlobDat && type != kAbs64)) { continue; }
            const Sym& s = d.symtab[si];
            if (s.st_shndx != SHN_UNDEF) { continue; } // the Consumer's own definition
            const char* name = d.strtab + s.st_name;
            const auto spelling = wanted(name, all_modules);
            if (!spelling) { continue; }
            Reference ref{
                .consumer = c,
                .width = spelling->width,
                .routine = spelling->routine,
                .known = spelling->known,
                .bound = 0,
                .name = {},
            };
            Addr bound = *at<const Addr>(base + r.r_offset);
            if (type == kAbs64) { bound -= static_cast<Addr>(r.r_addend); }
            if (bound >= lo && bound < hi) {
                // A lazy slot still in its own PLT: not bound yet.
                if (type == kJumpSlot) {
                    ref.name = name;
                    out.push_back(std::move(ref));
                }
                continue;
            }
            ref.bound = bound;
            out.push_back(std::move(ref));
        }
    }
}

/** @brief `dl_iterate_phdr` callback: collect one loaded object for the scan. */
int gatherObject(dl_phdr_info* info, std::size_t /*size*/, void* data) {
    auto* g = static_cast<Gather*>(data);
    try {
        Object o;
        o.base = info->dlpi_addr;
        o.lo = ~Addr{0};
        const Dyn* dyn = nullptr;
        for (int k = 0; std::cmp_less(k, info->dlpi_phnum); ++k) {
            const ElfW(Phdr) & ph = info->dlpi_phdr[k];
            if (ph.p_type == PT_LOAD) {
                o.lo = std::min(o.lo, info->dlpi_addr + ph.p_vaddr);
                o.hi = std::max(o.hi, info->dlpi_addr + ph.p_vaddr + ph.p_memsz);
            } else if (ph.p_type == PT_DYNAMIC) {
                dyn = at<const Dyn>(info->dlpi_addr + ph.p_vaddr);
            }
        }
        if (o.lo > o.hi) { o.lo = o.hi = 0; }
        const DynInfo d = readDynamic(dyn, info->dlpi_addr);
        // BLASius itself: the object holding this code, and its libraries by soname.
        o.blasius = (g->self >= o.lo && g->self < o.hi) || (d.soname != nullptr && isBlasiusLibrary(d.soname));
        if (!o.blasius && (d.needs_blasius || g->all_modules) && d.symtab != nullptr && d.strtab != nullptr) {
            const auto c = static_cast<std::uint32_t>(g->objects.size());
            readReferences(d, info->dlpi_addr, o.lo, o.hi, c, g->all_modules, g->refs);
            if (g->all_modules) { o.defines = countDefinitions(d); }
            o.path = info->dlpi_name != nullptr ? info->dlpi_name : "";
            o.named = true;
        }
        g->objects.push_back(std::move(o));
    } catch (...) {
        g->failed = true; // nothing may unwind through the loader
        return 1;
    }
    return 0;
}

/**
 * @brief The second pass: the names of the objects marked `named` without one yet, matched by load
 *        address.
 *
 * An object unloaded since the first pass keeps no name.
 */
struct NamePass {
    std::vector<Object>* objects{nullptr};
    bool failed{false};
};

/** @brief `dl_iterate_phdr` callback: record one loaded object's path. */
int nameObject(dl_phdr_info* info, std::size_t /*size*/, void* data) {
    auto* p = static_cast<NamePass*>(data);
    try {
        for (Object& o : *p->objects) {
            if (!o.named || !o.path.empty() || o.base != info->dlpi_addr) { continue; }
            if (info->dlpi_phnum > 0 && info->dlpi_name != nullptr) { o.path = info->dlpi_name; }
            break;
        }
    } catch (...) {
        p->failed = true;
        return 1;
    }
    return 0;
}

/** @brief The main program's path, for the report. */
std::string mainProgramPath() {
    char buf[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    return n > 0 ? std::string(buf, static_cast<std::size_t>(n)) : std::string{"<main program>"};
}

/**
 * @brief For bypassesOfAllModules(): drop what is no call of a Consumer. That is a `scipy_` name
 *        BLASius doesn't know unless a provider serves it, and every call a provider makes itself.
 */
void dropProviderCalls(const std::vector<Object>& objects, const std::vector<Reference>& refs, std::vector<Found>& found) {
    std::vector<std::vector<std::uint32_t>> takes(objects.size());
    for (const Reference& r : refs) {
        if (r.known) { takes[r.consumer].push_back(r.routine); }
    }
    std::vector<bool> provider(objects.size());
    for (std::size_t i = 0; i < objects.size(); ++i) {
        std::ranges::sort(takes[i]);
        const auto distinct = static_cast<std::size_t>(std::ranges::unique(takes[i]).begin() - takes[i].begin());
        provider[i] = objects[i].defines > 0 && objects[i].defines >= distinct;
    }
    std::erase_if(found,
                  [&](const Found& f) { return provider[f.consumer] || ((f.routine & kUnknownRoutine) != 0 && !provider[f.object]); });
}

/** @brief Scan every loaded object for Consumers whose standard names bind outside BLASius. */
void scanPlatform(Collector& out) {
    Gather g;
    g.all_modules = out.all_modules;
    g.self = reinterpret_cast<Addr>(&gatherObject);
    dl_iterate_phdr(&gatherObject, &g);
    if (g.failed) { throw std::bad_alloc(); }
    auto& objects = g.objects;

    // Load spans in address order, to map a bound address to its object.
    std::vector<std::uint32_t> by_address(objects.size());
    for (std::uint32_t i = 0; i < by_address.size(); ++i) {
        by_address[i] = i;
    }
    std::ranges::sort(by_address, [&](std::uint32_t a, std::uint32_t b) { return objects[a].lo < objects[b].lo; });
    const auto find = [&](Addr p) -> long {
        auto it = std::ranges::upper_bound(by_address, p, [&](Addr v, std::uint32_t i) { return v < objects[i].lo; });
        if (it == by_address.begin()) { return -1; }
        const auto i = *(it - 1);
        return p < objects[i].hi ? static_cast<long>(i) : -1;
    };

    // Where the loader will bind a lazy slot: global scope first, which
    // dlsym(RTLD_DEFAULT) searches, then the Consumer's own dependencies, which
    // dlsym on its handle searches. RTLD_NOLOAD maps nothing new, and finds
    // nothing for a Consumer unloaded since the pass.
    std::uint32_t open_for = UINT32_MAX;
    void* handle = nullptr;
    for (const Reference& r : g.refs) {
        Addr bound = r.bound;
        if (bound == 0) {
            void* at = dlsym(RTLD_DEFAULT, r.name.c_str());
            if (at == nullptr) {
                if (open_for != r.consumer) {
                    if (handle != nullptr) { dlclose(handle); }
                    const auto& path = objects[r.consumer].path;
                    handle = dlopen(path.empty() ? nullptr : path.c_str(), RTLD_LAZY | RTLD_NOLOAD);
                    open_for = r.consumer;
                }
                if (handle != nullptr) { at = dlsym(handle, r.name.c_str()); }
            }
            bound = reinterpret_cast<Addr>(at);
        }
        const long obj = bound != 0 ? find(bound) : -1;
        if (obj < 0 || objects[static_cast<std::size_t>(obj)].blasius || std::cmp_equal(obj, r.consumer)) { continue; }
        // A drop-in library called libblas.so.3 has the name of a real provider: ask the object itself, once.
        if (Object& target = objects[static_cast<std::size_t>(obj)]; !target.asked) {
            target.asked = true;
            target.blasius = definedByBlasius(at<const void>(bound));
            if (target.blasius) { continue; }
        }
        out.found.push_back({.consumer = r.consumer, .object = static_cast<std::uint32_t>(obj), .width = r.width, .routine = r.routine});
        objects[static_cast<std::size_t>(obj)].named = true;
    }
    if (handle != nullptr) { dlclose(handle); }
    if (out.all_modules) { dropProviderCalls(objects, g.refs, out.found); }
    if (out.found.empty()) { return; }

    // The names of the objects bound to, from a second pass under the lock.
    NamePass names{.objects = &objects};
    dl_iterate_phdr(&nameObject, &names);
    if (names.failed) { throw std::bad_alloc(); }
    out.paths.resize(objects.size());
    for (std::size_t i = 0; i < objects.size(); ++i) {
        if (!objects[i].named) { continue; }
        if (i == 0 && objects[i].path.empty()) {
            out.paths[i] = mainProgramPath();
        } else {
            out.paths[i] = objects[i].path.empty() ? std::string{"<unloaded>"} : objects[i].path;
        }
    }
}

#elif BLASIUS_SCAN_MACHO

// Under a two-level namespace each undefined symbol names, by library ordinal, the
// dylib it binds to, so that ordinal decides; DYLD_INSERT_LIBRARIES then
// produces no Bypass. Flat-namespace images and the dynamic-lookup and
// executable ordinals are resolved through dlsym(RTLD_DEFAULT) and dladdr.
// Not modelled: libblasius_override's forwarders are weak definitions, which dyld
// takes from a library loaded globally before it if that library is marked as
// having weak definitions of its own (Accelerate is not).
//
// The scan has two halves: what is read from the images, while none can be
// unmapped and dyld may not be called; then what only dyld can answer.

Generation currentGeneration() {
    const auto counts = isolation::image_counts();
    return {counts.added, counts.removed, true};
}

/** @brief One loaded Mach-O image, as the scan reads it. */
struct Image {
    std::string path;
    std::string install_name; /**< LC_ID_DYLIB; empty for the main program and bundles */
    const void* header{nullptr};
    std::vector<std::string> deps; /**< install names, in library-ordinal order */
    const symtab_command* symtab{nullptr};
    const dysymtab_command* dysymtab{nullptr};
    std::uintptr_t linkedit{0}; /**< address of __LINKEDIT's file offset 0 */
    bool blasius{false};
    bool consumer{false};
};

/** @brief A Consumer's undefined standard name. */
struct Reference {
    std::uint32_t consumer{0};
    std::uint32_t width{0};
    std::uint32_t routine{0};
    std::string library; /**< install name it is bound to; empty: found by a flat lookup */
    std::string name;
};

const char* dylibName(const load_command* lc) {
    const auto* d = reinterpret_cast<const dylib_command*>(lc);
    return reinterpret_cast<const char*>(lc) + d->dylib.name.offset;
}

/** @brief Read one Mach-O image's symbol and binding tables. */
void readImage(Image& im, const mach_header_64* header, std::intptr_t slide) {
    const auto* lc = reinterpret_cast<const load_command*>(header + 1);
    for (std::uint32_t i = 0; i < header->ncmds; ++i) {
        switch (lc->cmd) {
            case LC_ID_DYLIB: im.install_name = dylibName(lc); break;
            case LC_LOAD_DYLIB:
            case LC_LOAD_WEAK_DYLIB:
            case LC_REEXPORT_DYLIB:
            case LC_LOAD_UPWARD_DYLIB:
            case LC_LAZY_LOAD_DYLIB: im.deps.emplace_back(dylibName(lc)); break;
            case LC_SEGMENT_64: {
                const auto* seg = reinterpret_cast<const segment_command_64*>(lc);
                if (std::strncmp(seg->segname, SEG_LINKEDIT, sizeof seg->segname) == 0) {
                    im.linkedit = static_cast<std::uintptr_t>(slide) + seg->vmaddr - seg->fileoff;
                }
                break;
            }
            case LC_SYMTAB: im.symtab = reinterpret_cast<const symtab_command*>(lc); break;
            case LC_DYSYMTAB: im.dysymtab = reinterpret_cast<const dysymtab_command*>(lc); break;
            default: break;
        }
        lc = reinterpret_cast<const load_command*>(reinterpret_cast<const char*>(lc) + lc->cmdsize);
    }
}

/** @brief Add the standard names Consumer @p im, number @p c, leaves undefined and does not bind to BLASius. */
void readReferences(const Image& im, bool two_level, std::uint32_t c, std::vector<Reference>& out) {
    if (im.symtab == nullptr || im.dysymtab == nullptr || im.linkedit == 0) { return; }
    const auto* syms = reinterpret_cast<const nlist_64*>(im.linkedit + im.symtab->symoff);
    const auto* strs = reinterpret_cast<const char*>(im.linkedit + im.symtab->stroff);
    const std::uint32_t end = im.dysymtab->iundefsym + im.dysymtab->nundefsym;
    for (std::uint32_t k = im.dysymtab->iundefsym; k < end && k < im.symtab->nsyms; ++k) {
        const nlist_64& n = syms[k];
        if ((n.n_type & N_TYPE) != N_UNDF || (n.n_type & N_EXT) == 0) { continue; }
        const char* name = strs + n.n_un.n_strx;
        if (*name != '_') { continue; }
        ++name;
        Reference ref{.consumer = c, .name = name};
        if (!classify(name, ref.width, ref.routine)) { continue; }
        const unsigned ordinal = GET_LIBRARY_ORDINAL(n.n_desc);
        if (two_level && ordinal >= 1 && ordinal <= im.deps.size() && ordinal != DYNAMIC_LOOKUP_ORDINAL && ordinal != EXECUTABLE_ORDINAL) {
            ref.library = im.deps[ordinal - 1];
            if (isBlasiusLibrary(ref.library)) { continue; }
        }
        out.push_back(std::move(ref));
    }
}

void scanPlatform(Collector& out) {
    std::vector<Image> images;
    std::vector<Reference> references;
    Dl_info self{};
    const void* self_base = dladdr(reinterpret_cast<const void*>(&readImage), &self) != 0 ? self.dli_fbase : nullptr;
    isolation::with_loaded_images([&](std::span<const isolation::LoadedImage> loaded) {
        for (const auto& l : loaded) {
            Image im;
            im.path = l.path;
            im.header = l.header;
            readImage(im, l.header, l.slide);
            im.blasius = im.header == self_base || isBlasiusLibrary(im.path) || isBlasiusLibrary(im.install_name);
            im.consumer = !im.blasius && std::ranges::any_of(im.deps, [](const std::string& d) { return isBlasiusLibrary(d); });
            if (im.consumer) {
                readReferences(im, (l.header->flags & MH_TWOLEVEL) != 0, static_cast<std::uint32_t>(images.size()), references);
            }
            images.push_back(std::move(im));
        }
    });
    for (const auto& im : images) {
        out.paths.push_back(im.path);
    }
    const auto index_of = [&](auto&& matches) -> long {
        const auto at = std::ranges::find_if(images, matches);
        return at == images.end() ? -1 : static_cast<long>(at - images.begin());
    };

    for (const auto& ref : references) {
        long target = -1;
        if (!ref.library.empty()) {
            target = index_of([&](const Image& im) { return im.install_name == ref.library || im.path == ref.library; });
            if (target < 0) {
                out.paths.push_back(ref.library);
                target = static_cast<long>(out.paths.size() - 1);
            }
        } else {
            Dl_info at{};
            void* fn = dlsym(RTLD_DEFAULT, ref.name.c_str());
            if (fn == nullptr || dladdr(fn, &at) == 0) { continue; }
            target = index_of([&](const Image& im) { return im.header == at.dli_fbase; });
            if (target < 0 || images[static_cast<std::size_t>(target)].blasius) { continue; }
        }
        if (target == static_cast<long>(ref.consumer)) { continue; }
        out.found.push_back({ref.consumer, static_cast<std::uint32_t>(target), ref.width, ref.routine});
    }
}

#else

Generation currentGeneration() { return {0, 0, true}; }

/** @brief No scan on this platform: nothing is found. */
void scanPlatform(Collector&) {}

#endif

/** @brief The last scan result and the generation it was taken at. */
struct Cache {
    LogDeferringMutex mtx;
    bool valid{false};
    Generation generation{};
    Result result{};
};

/** @brief The process-wide scan cache; never destroyed. */
Cache& cache() {
    // Leaked: a Swap or first use may run during static destruction.
    static auto* c = new Cache();
    return *c;
}

std::atomic<std::uint64_t> g_scans{0};

/**
 * @brief A full scan into the cache.
 *
 * Callers hold cache().mtx.
 */
void rescanLocked(Cache& c) {
    // The generation is read first, so an object loaded during the scan makes
    // the next request rescan.
    const Generation g = currentGeneration();
    c.valid = false;
    Collector found;
    scanPlatform(found);
    c.result = summarise(found);
    c.generation = g;
    c.valid = g.known;
    g_scans.fetch_add(1, std::memory_order_relaxed);
}

} // namespace

bool isBlasiusLibraryName(std::string_view path) { return isBlasiusLibrary(path); }

std::vector<BypassEntry> bypassesAt(config::IndexWidth width) {
    try {
        auto& c = cache();
        std::scoped_lock lk(c.mtx);
        if (!c.valid || !(currentGeneration() == c.generation)) { rescanLocked(c); }
        return c.result[width == config::IndexWidth::ILP64 ? 1 : 0];
    } catch (...) {
        return {}; // best-effort: a failed scan reports nothing
    }
}

std::optional<std::vector<BypassEntry>> bypassesOfAllModules([[maybe_unused]] config::IndexWidth width) {
#if BLASIUS_SCAN_ELF
    Collector found{.all_modules = true};
    scanPlatform(found);
    return std::move(summarise(found)[width == config::IndexWidth::ILP64 ? 1 : 0]);
#else
    return std::nullopt;
#endif
}

std::uint64_t consumerScanCount() { return g_scans.load(std::memory_order_relaxed); }

std::uint64_t rescanConsumersForBenchmark() {
    auto& c = cache();
    std::scoped_lock lk(c.mtx);
    const auto started = std::chrono::steady_clock::now();
    rescanLocked(c);
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - started).count());
}

} // namespace blasius::detail
