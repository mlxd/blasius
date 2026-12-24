// SPDX-License-Identifier: Apache-2.0
/**
 * @file elf_rebind.cpp
 * @brief ELF targeted rebinding.
 *
 * Ported from the rebinding-gates prototype (docs/findings/rebinding-gates.md;
 * its walker is kept as the test oracle tests/prototype/rebind_fast.h),
 * with the decision rule unchanged: weak definitions are rebound (the
 * RF_SKIP_WEAK experiment is gone), TLS and hidden-only versions are skipped.
 * Additions over the prototype: errors are statuses, slots outside writable
 * memory are skipped instead of written, RELRO is lifted and restored exactly
 * over the pages the loader protected, and IFUNC handles are closed again.
 */

#include "elf_rebind.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <new>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <dlfcn.h>
#endif

#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
/**
 * @brief 1 where this file can walk ELF relocations (Linux/glibc, x86_64 or aarch64), else 0.
 *
 * Elsewhere only the portable entry points are compiled, and the rest return
 * RebindStatus::Unsupported.
 */
#define BLASIUS_ELF_REBIND 1
#include <climits>
#include <cstring>
#include <elf.h>
#include <fnmatch.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#else
#define BLASIUS_ELF_REBIND 0
#endif

namespace blasius::isolation {

const char* to_string(RebindStatus s) noexcept {
    switch (s) {
        case RebindStatus::Ok: return "ok";
        case RebindStatus::Unsupported: return "rebinding unsupported on this platform";
        case RebindStatus::InvalidObject: return "invalid object";
        case RebindStatus::ProtectFailed: return "could not make RELRO writable";
        case RebindStatus::RestoreFailed: return "could not restore RELRO protection";
        case RebindStatus::OutOfMemory: return "out of memory";
    }
    return "unknown rebind status";
}

bool LoadedObjects::contains(std::uintptr_t base) const noexcept { return std::ranges::binary_search(objects_, base); }

OwnedObjects::OwnedObjects(OwnedObjects&& other) noexcept : maps_(std::move(other.maps_)), handles_(std::move(other.handles_)) {
    other.maps_.clear();
    other.handles_.clear();
}

OwnedObjects& OwnedObjects::operator=(OwnedObjects&& other) noexcept {
    if (this != &other) {
        clear();
        maps_ = std::move(other.maps_);
        handles_ = std::move(other.handles_);
        other.maps_.clear();
        other.handles_.clear();
    }
    return *this;
}

OwnedObjects::~OwnedObjects() { clear(); }

#if BLASIUS_ELF_REBIND

namespace {

static_assert(sizeof(void*) == 8, "rebinding handles ELF64 only");

#ifdef __x86_64__
constexpr unsigned kJumpSlot = R_X86_64_JUMP_SLOT;
constexpr unsigned kGlobDat = R_X86_64_GLOB_DAT;
constexpr unsigned kAbs64 = R_X86_64_64;
#else
constexpr unsigned kJumpSlot = R_AARCH64_JUMP_SLOT;
constexpr unsigned kGlobDat = R_AARCH64_GLOB_DAT;
constexpr unsigned kAbs64 = R_AARCH64_ABS64;
#endif

/** @brief The native-width ELF types (ElfW picks Elf64_* here). */
using Addr = ElfW(Addr);
using Sym = ElfW(Sym);
using Rela = ElfW(Rela);
using Half = ElfW(Half);

/**
 * @brief The ELF dynamic section, link_map and relocations give addresses as integers; this is the
 *        walker's one integer-to-pointer conversion.
 */
template <typename T>
T* at(Addr a) noexcept {
    return reinterpret_cast<T*>(a); // NOLINT(performance-no-int-to-ptr): ELF structures hold addresses as integers
}

/**
 * @brief The shared runtime: never owned, even when a provider's load brought it in.
 *
 * Its references (allocator, unwinder, OpenMP) must keep normal resolution.
 */
bool is_shared_runtime(const char* path) noexcept {
    if (path == nullptr) { return true; }
    const char* slash = std::strrchr(path, '/');
    const char* base = (slash != nullptr) ? slash + 1 : path;
    if ((*base) == 0) { return true; }
    static constexpr const char* kPrefixes[] = {
        "libc.so",      "libm.so", "libpthread.so", "libdl.so", "librt.so",   "ld-linux", "libgcc_s.so",
        "libstdc++.so", "libgomp", "libomp",        "libiomp5", "linux-vdso", "libmvec",  "libatomic",
        "libasan",      "libtsan", "libubsan",      "liblsan",  "libhwasan",
    };
    return std::ranges::any_of(kPrefixes, [base](const char* p) { return std::strncmp(base, p, std::strlen(p)) == 0; });
}

/** @brief The DT_GNU_HASH hash of @p s (Bernstein's h * 33 + c), as the loader computes it. */
uint32_t gnu_hash(const char* s) noexcept {
    uint32_t h = 5381;
    for (; (*s) != 0; ++s) {
        h = (h * 33) + static_cast<unsigned char>(*s);
    }
    return h;
}

/** @brief The classic System V ELF hash of @p s, for objects with only a DT_HASH table. */
uint32_t sysv_hash(const char* s) noexcept {
    uint32_t h = 0;
    for (; (*s) != 0; ++s) {
        h = (h << 4) + static_cast<unsigned char>(*s);
        const uint32_t g = h & 0xf0000000U;
        if (g != 0U) { h ^= g >> 24; }
        h &= ~g;
    }
    return h;
}

/** @brief A half-open address range [lo, hi). */
struct Range {
    Addr lo = 0, hi = 0;
    [[nodiscard]] bool contains(Addr p) const noexcept { return p >= lo && p < hi; }
};

/** @brief One owned object, with its dynamic tables read in place. */
struct Object {
    link_map* map = nullptr; /**< null for an object read inside dl_iterate_phdr */
    Addr base = 0;
    const ElfW(Dyn) * dyn = nullptr; /**< its dynamic section */
    const Sym* symtab = nullptr;
    const char* strtab = nullptr;
    const Half* versym = nullptr;
    // DT_GNU_HASH
    uint32_t nbuckets = 0, symoffset = 0, bloom_size = 0, bloom_shift = 0;
    const Addr* bloom = nullptr;
    const uint32_t* buckets = nullptr;
    const uint32_t* chain = nullptr;
    // DT_HASH
    const uint32_t* sysv = nullptr;
    // Relocations
    const Rela* jmprel = nullptr;
    std::size_t jmprel_count = 0;
    const Rela* rela = nullptr;
    std::size_t rela_count = 0;
    // Memory layout, from the program headers
    Range span;        /**< lowest to highest PT_LOAD byte */
    Range relro;       /**< the pages the loader made read-only */
    Range writable[8]; /**< PF_W PT_LOAD segments */
    int nwritable = 0;
    bool have_phdrs = false;
    void* ifunc_handle = nullptr; /**< NOLOAD handle, opened on first IFUNC */
};

/**
 * @brief Reads the dynamic section. glibc stores relocated pointers there; an unrelocated
 *        (below-base) value is relocated here.
 */
void read_dynamic(Object& o) noexcept {
    const Addr base = o.base;
    auto ptr = [base](Addr p) { return p < base ? p + base : p; };
    std::size_t jmprel_size = 0;
    std::size_t rela_size = 0;
    bool plt_is_rela = true;
    for (const ElfW(Dyn)* d = o.dyn; (d != nullptr) && d->d_tag != DT_NULL; ++d) {
        switch (d->d_tag) {
            case DT_SYMTAB: o.symtab = at<const Sym>(ptr(d->d_un.d_ptr)); break;
            case DT_STRTAB: o.strtab = at<const char>(ptr(d->d_un.d_ptr)); break;
            case DT_VERSYM: o.versym = at<const Half>(ptr(d->d_un.d_ptr)); break;
            case DT_HASH: o.sysv = at<const uint32_t>(ptr(d->d_un.d_ptr)); break;
            case DT_GNU_HASH: {
                const auto* g = at<const uint32_t>(ptr(d->d_un.d_ptr));
                o.nbuckets = g[0];
                o.symoffset = g[1];
                o.bloom_size = g[2];
                o.bloom_shift = g[3];
                o.bloom = reinterpret_cast<const Addr*>(g + 4);
                o.buckets = reinterpret_cast<const uint32_t*>(o.bloom + o.bloom_size);
                o.chain = o.buckets + o.nbuckets;
                break;
            }
            case DT_JMPREL: o.jmprel = at<const Rela>(ptr(d->d_un.d_ptr)); break;
            case DT_PLTRELSZ: jmprel_size = d->d_un.d_val; break;
            case DT_PLTREL: plt_is_rela = d->d_un.d_val == DT_RELA; break;
            case DT_RELA: o.rela = at<const Rela>(ptr(d->d_un.d_ptr)); break;
            case DT_RELASZ: rela_size = d->d_un.d_val; break;
            default: break;
        }
    }
    if (o.nbuckets == 0 || o.bloom_size == 0) { o.buckets = nullptr; }
    if ((o.sysv != nullptr) && o.sysv[0] == 0) { o.sysv = nullptr; }
    o.jmprel_count = ((o.jmprel != nullptr) && plt_is_rela) ? jmprel_size / sizeof(Rela) : 0;
    o.rela_count = (o.rela != nullptr) ? rela_size / sizeof(Rela) : 0;
}

/** @brief The context scan_phdrs() receives through dl_iterate_phdr: the objects to fill and the page size. */
struct PhdrScan {
    std::vector<Object>* objects;
    Addr page;
};

/**
 * @brief dl_iterate_phdr callback: fill each owned object's load span, RELRO range and writable segments.
 *
 * The link_map has no program headers; dl_iterate_phdr is the portable way to
 * reach them. An object is matched by load base and link_map name.
 * @param[in] info The object the loader is reporting.
 * @param[in,out] data The PhdrScan to fill.
 * @return 0, so the iteration visits every object.
 */
int scan_phdrs(dl_phdr_info* info, std::size_t /*unused*/, void* data) noexcept {
    auto* scan = static_cast<PhdrScan*>(data);
    for (Object& o : *scan->objects) {
        if (o.have_phdrs || o.base != info->dlpi_addr) { continue; }
        // glibc reports an object's own l_name as dlpi_name: comparing the pointers names it
        // without reading another object's name, which a concurrent dlclose may free.
        if (info->dlpi_name != o.map->l_name) { continue; }
        o.have_phdrs = true;
        o.span.lo = ~Addr{0};
        for (int k = 0; std::cmp_less(k, info->dlpi_phnum); ++k) {
            const ElfW(Phdr) & ph = info->dlpi_phdr[k];
            const Addr lo = info->dlpi_addr + ph.p_vaddr;
            const Addr hi = lo + ph.p_memsz;
            if (ph.p_type == PT_LOAD) {
                o.span.lo = std::min(o.span.lo, lo);
                o.span.hi = std::max(o.span.hi, hi);
                if (((ph.p_flags & PF_W) != 0U) && o.nwritable < 8) { o.writable[o.nwritable++] = {.lo = lo, .hi = hi}; }
            } else if (ph.p_type == PT_GNU_RELRO) {
                // The loader protects whole pages only: the start rounds down,
                // and a partial last page stays writable with the data after it.
                o.relro = {.lo = lo & ~(scan->page - 1), .hi = hi & ~(scan->page - 1)};
            }
        }
        if (o.span.lo > o.span.hi) { o.span = {}; }
        break;
    }
    return 0;
}

/** @brief The owned objects, read and indexed for lookup. */
class OwnedSet {
  public:
    /**
     * @brief Read the dynamic tables and program headers of @p owned and index them by address.
     * @return RebindStatus::InvalidObject when an object is null, has no dynamic section, or no program headers were found.
     */
    RebindStatus init(std::span<link_map* const> owned) {
        objects_.resize(owned.size());
        for (std::size_t i = 0; i < owned.size(); ++i) {
            if ((owned[i] == nullptr) || (owned[i]->l_ld == nullptr)) { return RebindStatus::InvalidObject; }
            objects_[i].map = owned[i];
            objects_[i].base = owned[i]->l_addr;
            objects_[i].dyn = owned[i]->l_ld;
            read_dynamic(objects_[i]);
        }
        PhdrScan scan{.objects = &objects_, .page = static_cast<Addr>(sysconf(_SC_PAGESIZE))};
        dl_iterate_phdr(scan_phdrs, &scan);
        for (const Object& o : objects_) {
            if (!o.have_phdrs) { return RebindStatus::InvalidObject; }
        }
        by_address_.resize(objects_.size());
        for (std::size_t i = 0; i < objects_.size(); ++i) {
            by_address_[i] = i;
        }
        std::ranges::sort(by_address_, [this](std::size_t a, std::size_t b) { return objects_[a].span.lo < objects_[b].span.lo; });
        return RebindStatus::Ok;
    }

    OwnedSet() = default;
    OwnedSet(const OwnedSet&) = delete;
    OwnedSet& operator=(const OwnedSet&) = delete;
    OwnedSet(OwnedSet&&) = delete;
    OwnedSet& operator=(OwnedSet&&) = delete;
    /** @brief Closes the NOLOAD handles opened to resolve IFUNC definitions. */
    ~OwnedSet() {
        for (Object& o : objects_) {
            if (o.ifunc_handle != nullptr) { dlclose(o.ifunc_handle); }
        }
    }

    /** @brief The number of owned objects. */
    [[nodiscard]] std::size_t size() const noexcept { return objects_.size(); }
    Object& operator[](std::size_t i) noexcept { return objects_[i]; }

    /** @brief Index of the owned object whose load span holds @p p, or -1. */
    [[nodiscard]] long find(Addr p) const noexcept {
        std::size_t lo = 0;
        std::size_t hi = by_address_.size();
        while (lo < hi) {
            const std::size_t mid = lo + ((hi - lo) / 2);
            const Object& o = objects_[by_address_[mid]];
            if (p < o.span.lo) {
                hi = mid;
            } else if (p >= o.span.hi) {
                lo = mid + 1;
            } else {
                return static_cast<long>(by_address_[mid]);
            }
        }
        return -1;
    }

  private:
    std::vector<Object> objects_;
    std::vector<std::size_t> by_address_;
};

/**
 * @brief Whether a symbol table entry is a definition another object may bind to.
 *
 * HiddenVersion is told apart from No so that a walk can count a slot it skipped
 * because the only definition has a hidden version (dlsym skips it too).
 */
enum class Defined : std::uint8_t { Yes, No, HiddenVersion };

/** @brief Classify symbol @p i of @p o: a visible global, weak or unique definition, a hidden-version one, or neither. */
Defined is_definition(const Object& o, uint32_t i) noexcept {
    const Sym& s = o.symtab[i];
    const unsigned bind = ELF64_ST_BIND(s.st_info);
    const unsigned type = ELF64_ST_TYPE(s.st_info);
    if (s.st_shndx == SHN_UNDEF || (s.st_value == 0 && type != STT_TLS)) { return Defined::No; }
    if (bind != STB_GLOBAL && bind != STB_WEAK && bind != STB_GNU_UNIQUE) { return Defined::No; }
    const unsigned vis = ELF64_ST_VISIBILITY(s.st_other);
    if (vis == STV_HIDDEN || vis == STV_INTERNAL) { return Defined::No; }
    if (o.versym != nullptr) {
        if ((o.versym[i] & 0x8000) != 0) { return Defined::HiddenVersion; }
        if ((o.versym[i] & 0x7fff) == VER_NDX_LOCAL) { return Defined::No; }
    }
    return Defined::Yes;
}

/** @brief The definition of @p name in @p o: one GNU-hash probe (or a DT_HASH chain). */
const Sym* lookup(const Object& o, const char* name, uint32_t gh, uint32_t& sh, bool& sh_done, bool& hidden_seen) noexcept {
    if ((o.symtab == nullptr) || (o.strtab == nullptr)) { return nullptr; }
    if (o.buckets != nullptr) {
        constexpr unsigned kBits = 8 * sizeof(Addr);
        const Addr word = o.bloom[(gh / kBits) & (o.bloom_size - 1)];
        if (((word >> (gh % kBits)) & (word >> ((gh >> o.bloom_shift) % kBits)) & 1) == 0U) { return nullptr; }
        uint32_t i = o.buckets[gh % o.nbuckets];
        if (i < o.symoffset) { return nullptr; }
        for (;; ++i) {
            const uint32_t h2 = o.chain[i - o.symoffset];
            if ((h2 | 1) == (gh | 1) && std::strcmp(name, o.strtab + o.symtab[i].st_name) == 0) {
                const Defined d = is_definition(o, i);
                if (d == Defined::Yes) { return &o.symtab[i]; }
                if (d == Defined::HiddenVersion) { hidden_seen = true; }
            }
            if ((h2 & 1) != 0U) { return nullptr; }
        }
    }
    if (o.sysv != nullptr) {
        if (!sh_done) {
            sh = sysv_hash(name);
            sh_done = true;
        }
        const uint32_t nb = o.sysv[0];
        const uint32_t* bucket = o.sysv + 2;
        const uint32_t* chain = bucket + nb;
        for (uint32_t i = bucket[sh % nb]; i != 0U; i = chain[i]) {
            if (std::strcmp(name, o.strtab + o.symtab[i].st_name) != 0) { continue; }
            const Defined d = is_definition(o, i);
            if (d == Defined::Yes) { return &o.symtab[i]; }
            if (d == Defined::HiddenVersion) { hidden_seen = true; }
        }
    }
    return nullptr;
}

/** @brief Lifts RELRO on one object's protected pages on first need, restores on exit. */
class RelroGuard {
  public:
    explicit RelroGuard(const Range& r) noexcept : range_(r) {}
    bool lift() noexcept {
        if (lifted_) { return true; }
        if (mprotect(at<void>(range_.lo), range_.hi - range_.lo, PROT_READ | PROT_WRITE) != 0) { return false; }
        lifted_ = true;
        return true;
    }
    bool restore() noexcept {
        if (!lifted_) { return true; }
        lifted_ = false;
        return mprotect(at<void>(range_.lo), range_.hi - range_.lo, PROT_READ) == 0;
    }
    RelroGuard(const RelroGuard&) = delete;
    RelroGuard& operator=(const RelroGuard&) = delete;
    RelroGuard(RelroGuard&&) = delete;
    RelroGuard& operator=(RelroGuard&&) = delete;
    ~RelroGuard() { restore(); }

  private:
    Range range_;
    bool lifted_ = false;
};

/**
 * @brief Whether all eight bytes of @p slot lie in one of @p o's writable PT_LOAD segments.
 *
 * A slot that is neither there nor in RELRO is skipped rather than written: writing
 * it could fault.
 */
bool slot_writable(const Object& o, Addr slot) noexcept {
    for (int k = 0; k < o.nwritable; ++k) {
        if (o.writable[k].contains(slot) && o.writable[k].contains(slot + sizeof(Addr) - 1)) { return true; }
    }
    return false;
}

/**
 * @brief Rebind one owned object's relocations that resolved outside the owned set.
 *
 * For each JUMP_SLOT, GLOB_DAT and ABS64 relocation with a symbol, the slot's
 * current target is looked up in the owned set; if it lies outside (or is a lazy
 * slot still pointing into its own PLT), the first owned object in lookup order
 * that defines the name supplies the new value. RELRO is lifted on first write
 * and restored when the walk leaves the object.
 * @param owned The owned set, in lookup order.
 * @param self Index in @p owned of the object to walk.
 * @param options Dry run or write, and where to record rewrites.
 * @param[in,out] counts Incremented as the walk goes.
 * @return RebindStatus::Ok, or the first failure; earlier writes stay.
 */
RebindStatus walk_object(OwnedSet& owned, std::size_t self, const RebindOptions& options, RebindCounts& counts) {
    Object& me = owned[self];
    if ((me.symtab == nullptr) || (me.strtab == nullptr)) { return RebindStatus::Ok; }
    RelroGuard relro(me.relro);
    const Rela* tables[2] = {me.jmprel, me.rela};
    const std::size_t sizes[2] = {me.jmprel_count, me.rela_count};
    for (int t = 0; t < 2; ++t) {
        for (std::size_t k = 0; k < sizes[t]; ++k) {
            const Rela& r = tables[t][k];
            const unsigned type = ELF64_R_TYPE(r.r_info);
            const auto si = static_cast<uint32_t>(ELF64_R_SYM(r.r_info));
            if ((si == 0U) || (type != kJumpSlot && type != kGlobDat && type != kAbs64)) { continue; }
            ++counts.relocations;
            const Addr slot_addr = me.base + r.r_offset;
            auto* slot = at<Addr>(slot_addr);
            const Addr addend = type == kAbs64 ? static_cast<Addr>(r.r_addend) : 0;
            const Addr current = *slot;
            const long at = owned.find(current - addend);
            // A lazy slot still pointing into its own object's PLT is unresolved:
            // it would resolve global-first on first call, so it counts as outside.
            const bool own_plt = type == kJumpSlot && std::cmp_equal(at, self);
            if (at >= 0 && !own_plt) { continue; }
            const char* name = me.strtab + me.symtab[si].st_name;
            if ((*name) == 0) { continue; }
            ++counts.outside;

            const uint32_t gh = gnu_hash(name);
            uint32_t sh = 0;
            bool sh_done = false;
            bool hidden_seen = false;
            const Sym* def = nullptr;
            std::size_t def_obj = 0;
            for (std::size_t q = 0; q < owned.size() && (def == nullptr); ++q) {
                def = lookup(owned[q], name, gh, sh, sh_done, hidden_seen);
                if (def != nullptr) { def_obj = q; }
            }
            if (def == nullptr) {
                if (hidden_seen) { ++counts.skipped; }
                continue;
            }
            const unsigned stt = ELF64_ST_TYPE(def->st_info);
            if (stt == STT_TLS || def->st_shndx == SHN_ABS) {
                ++counts.skipped;
                continue;
            }
            Object& dobj = owned[def_obj];
            Addr target = dobj.base + def->st_value;
            if (stt == STT_GNU_IFUNC) {
                // The resolver picks the implementation; dlsym on the defining
                // object's own handle runs it the way the loader would.
                if (dobj.ifunc_handle == nullptr) { dobj.ifunc_handle = dlopen(dobj.map->l_name, RTLD_LAZY | RTLD_NOLOAD); }
                target = (dobj.ifunc_handle != nullptr) ? reinterpret_cast<Addr>(dlsym(dobj.ifunc_handle, name)) : 0;
                if ((target == 0U) || owned.find(target) < 0) {
                    ++counts.skipped;
                    continue;
                }
            }
            const Addr value = target + addend;
            if (current == value) { continue; }
            const bool in_relro = me.relro.contains(slot_addr);
            if (!in_relro && !slot_writable(me, slot_addr)) {
                ++counts.skipped; // e.g. a text relocation: never written
                continue;
            }
            const bool function = stt == STT_FUNC || stt == STT_GNU_IFUNC;
            if (options.record != nullptr) {
                options.record->push_back(Rewrite{
                    .object = me.map,
                    .slot = slot_addr,
                    .old_value = current,
                    .new_value = value,
                    .name = name,
                    .function = function,
                });
            }
            if (options.write) {
                if (in_relro && !relro.lift()) { return RebindStatus::ProtectFailed; }
                *slot = value;
            }
            ++(function ? counts.rebound_functions : counts.rebound_data);
        }
    }
    return relro.restore() ? RebindStatus::Ok : RebindStatus::RestoreFailed;
}

} // namespace

namespace {

/** @brief The PT_DYNAMIC section of the object @p info reports, or null. */
const ElfW(Dyn) * dynamic_of(const dl_phdr_info* info) noexcept {
    for (int k = 0; std::cmp_less(k, info->dlpi_phnum); ++k) {
        if (info->dlpi_phdr[k].p_type == PT_DYNAMIC) { return at<const ElfW(Dyn)>(info->dlpi_addr + info->dlpi_phdr[k].p_vaddr); }
    }
    return nullptr;
}

/** @brief An address inside the object @p info reports (its lowest PT_LOAD byte), or 0. */
Addr inside_of(const dl_phdr_info* info) noexcept {
    Addr first = ~Addr{0};
    for (int k = 0; std::cmp_less(k, info->dlpi_phnum); ++k) {
        if (info->dlpi_phdr[k].p_type == PT_LOAD) { first = std::min(first, info->dlpi_phdr[k].p_vaddr); }
    }
    return first == ~Addr{0} ? 0 : info->dlpi_addr + first;
}

/** @brief The DT_STRTAB of the dynamic section @p dyn of an object loaded at @p base, or null. */
const char* string_table(Addr base, const ElfW(Dyn) * dyn) noexcept {
    for (const ElfW(Dyn)* d = dyn; (d != nullptr) && d->d_tag != DT_NULL; ++d) {
        if (d->d_tag == DT_STRTAB) { return at<const char>(d->d_un.d_ptr < base ? d->d_un.d_ptr + base : d->d_un.d_ptr); }
    }
    return nullptr;
}

/** @brief Calls @p f(name) for each DT_NEEDED entry of the dynamic section @p dyn of an object loaded at @p base. */
template <class F>
void for_each_needed(Addr base, const ElfW(Dyn) * dyn, F&& f) {
    const char* strtab = string_table(base, dyn);
    if (strtab == nullptr) { return; }
    for (const ElfW(Dyn)* d = dyn; d->d_tag != DT_NULL; ++d) {
        if (d->d_tag == DT_NEEDED) { f(strtab + d->d_un.d_val); }
    }
}

/** @brief The DT_SONAME of the dynamic section @p dyn of an object loaded at @p base, or null. */
const char* soname_of(Addr base, const ElfW(Dyn) * dyn) noexcept {
    const char* strtab = string_table(base, dyn);
    if (strtab == nullptr) { return nullptr; }
    for (const ElfW(Dyn)* d = dyn; d->d_tag != DT_NULL; ++d) {
        if (d->d_tag == DT_SONAME) { return strtab + d->d_un.d_val; }
    }
    return nullptr;
}

/** @brief The file name part of @p path. */
std::string_view file_of(std::string_view path) noexcept {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

/** @brief An Object for the object loaded at @p base, with its dynamic tables read, but no program headers. */
Object make_object(Addr base, const ElfW(Dyn) * dyn) noexcept {
    Object o;
    o.base = base;
    o.dyn = dyn;
    read_dynamic(o);
    return o;
}

/** @brief Number of dynamic symbols, from DT_HASH or the GNU hash chains. */
uint32_t symbol_count(const Object& o) noexcept {
    if (o.sysv != nullptr) { return o.sysv[1]; }
    if (o.buckets == nullptr) { return 0; }
    uint32_t last = 0;
    for (uint32_t b = 0; b < o.nbuckets; ++b) {
        last = std::max(last, o.buckets[b]);
    }
    if (last < o.symoffset) { return o.symoffset; }
    while ((o.chain[last - o.symoffset] & 1) == 0U) {
        ++last;
    }
    return last + 1;
}

/** @brief The directory part of @p path, empty when it has none. */
std::string_view directory_of(std::string_view path) noexcept {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

/**
 * @brief One loaded object as dl_iterate_phdr reports it, copied out while the callback runs.
 *
 * Copies, not pointers: once the callback returns, another thread's dlclose may unmap the object.
 * Its path (`dlpi_name`) is never read here. The path lives in the loader's heap, which that
 * dlclose frees, and ThreadSanitizer's dl_iterate_phdr interceptor marks the name's characters as
 * safe to read but not its terminating NUL, so copying the path of an object another thread then
 * unloads is reported as a race. The soname and DT_NEEDED names live in the mapped image, and a
 * path, where one is needed, comes from the kernel (MappedFiles).
 */
struct Mapped {
    Addr base = 0;                   /**< `dlpi_addr` */
    Addr inside = 0;                 /**< an address inside the object (its first PT_LOAD byte) */
    std::string soname;              /**< DT_SONAME, or empty */
    std::vector<std::string> needed; /**< DT_NEEDED, in order */
};

/** @brief What gather_mapped() fills: every loaded object, in load order. */
struct MappedList {
    std::vector<Mapped> objects;
    bool failed = false; /**< an allocation failed; the list is incomplete */
};

/** @brief `dl_iterate_phdr` callback: copy out one loaded object's identity and its dynamic names. */
int gather_mapped(dl_phdr_info* info, std::size_t /*size*/, void* data) noexcept {
    auto* list = static_cast<MappedList*>(data);
    try {
        Mapped m;
        m.base = info->dlpi_addr;
        m.inside = inside_of(info);
        if (const auto* dyn = dynamic_of(info); dyn != nullptr) {
            if (const char* soname = soname_of(m.base, dyn); soname != nullptr) { m.soname = soname; }
            for_each_needed(m.base, dyn, [&](const char* needed) { m.needed.emplace_back(needed); });
        }
        list->objects.push_back(std::move(m));
    } catch (...) { // nothing may unwind through the loader
        list->failed = true;
        return 1;
    }
    return 0;
}

/** @brief Every loaded object, in load order; throws std::bad_alloc when the copy could not be made. */
std::vector<Mapped> mapped_objects() {
    MappedList list;
    dl_iterate_phdr(gather_mapped, &list);
    if (list.failed) { throw std::bad_alloc(); }
    return std::move(list.objects);
}

/**
 * @brief The files mapped into this process and where, from the kernel (`/proc/self/maps`).
 *
 * The path of a loaded object, read without touching the loader's memory: the file mapped at an
 * address inside it. The kernel spells it with symbolic links resolved.
 */
class MappedFiles {
  public:
    MappedFiles() {
        std::ifstream maps("/proc/self/maps");
        std::string line;
        while (std::getline(maps, line)) {
            // lo-hi perms offset dev inode path
            const auto path = line.find('/');
            if (path == std::string::npos) { continue; }
            char* end = nullptr;
            const Addr lo = std::strtoull(line.c_str(), &end, 16);
            const Addr hi = (end != nullptr && *end == '-') ? std::strtoull(end + 1, nullptr, 16) : 0;
            files_.push_back({.lo = lo, .hi = hi, .path = line.substr(path)});
        }
    }

    /** @brief The path of the file mapped at @p address, or empty. */
    [[nodiscard]] std::string_view at(Addr address) const noexcept {
        const auto it = std::ranges::find_if(files_, [address](const File& f) { return address >= f.lo && address < f.hi; });
        return it == files_.end() ? std::string_view{} : std::string_view{it->path};
    }

  private:
    /** @brief One mapping of a file. */
    struct File {
        Addr lo = 0, hi = 0;
        std::string path;
    };
    std::vector<File> files_;
};

/** @brief The file name @p m answers to: its soname, else the file name of its path. */
std::string_view file_name_of(const Mapped& m, const MappedFiles& files) noexcept {
    return !m.soname.empty() ? std::string_view{m.soname} : file_of(files.at(m.inside));
}

/** @brief Whether @p m is part of the shared runtime (is_shared_runtime()), by its file name. */
bool is_runtime(const Mapped& m, const MappedFiles& files) {
    const std::string file{file_name_of(m, files)};
    return is_shared_runtime(file.c_str());
}

/** @brief Whether @p m's file name matches one of the preset's layer names (shell globs). */
bool is_named_layer(const Mapped& m, const MappedFiles& files, std::span<const std::string_view> layers) {
    const std::string file{file_name_of(m, files)};
    return std::ranges::any_of(layers,
                               [&file](std::string_view layer) { return fnmatch(std::string{layer}.c_str(), file.c_str(), 0) == 0; });
}

/**
 * @brief Pin @p m and add it to the owned set (see OwnedObjects), or leave it out.
 *
 * The object is opened by the path the kernel gives with `RTLD_NOLOAD` and must be the very object
 * the pass saw: dladdr names the same link_map for an address inside it. One no longer mapped, or
 * another object now at that address, is left out: the copy the pass saw is gone, so it is not the
 * provider's (the provider holds its own closure). Nothing in its link_map is read before it is
 * made `RTLD_NODELETE`, so never freed.
 */
void pin(const Mapped& m, const std::string& path, std::vector<link_map*>& maps, std::vector<void*>& handles) noexcept {
    if (path.empty() || m.inside == 0) { return; }
    void* probe = dlopen(path.c_str(), RTLD_LAZY | RTLD_NOLOAD);
    if (probe == nullptr) { return; }
    link_map* lm = nullptr;
    link_map* at_address = nullptr;
    Dl_info info{};
    const bool same = dlinfo(probe, RTLD_DI_LINKMAP, static_cast<void*>(&lm)) == 0 && (lm != nullptr) &&
        dladdr1(at<const void>(m.inside), &info, reinterpret_cast<void**>(&at_address), RTLD_DL_LINKMAP) != 0 && at_address == lm;
    void* held = same ? dlopen(path.c_str(), RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE) : nullptr;
    dlclose(probe);
    if (held == nullptr) { return; }
    // Both have room: the caller reserved one slot per candidate.
    handles.push_back(held);
    maps.push_back(lm);
}

/**
 * @brief The owned set of the provider @p handle holds (owned_objects(), dependency_objects()).
 * @param before The snapshot before a runtime load, or null for a provider mapped before BLASius opened it.
 */
RebindStatus collect(void* handle, const LoadedObjects* before, std::span<const std::string_view> layers, std::vector<link_map*>& maps,
                     std::vector<void*>& handles) {
    link_map* own = nullptr;
    if ((handle == nullptr) || dlinfo(handle, RTLD_DI_LINKMAP, static_cast<void*>(&own)) != 0 || (own == nullptr)) {
        return RebindStatus::InvalidObject;
    }
    // The caller holds the provider open (RTLD_NODELETE), so its own link_map is safe to read.
    const std::vector<Mapped> all = mapped_objects();
    const MappedFiles files;
    const auto self = std::ranges::find_if(all, [&](const Mapped& m) { return m.base == own->l_addr; });
    if (self == all.end()) { return RebindStatus::InvalidObject; }
    const auto self_index = static_cast<std::size_t>(self - all.begin());

    std::vector<std::size_t> picked{self_index};
    std::vector<bool> taken(all.size(), false);
    taken[self_index] = true;
    // The DT_NEEDED closure, breadth first: each name binds to the first loaded object that
    // answers to it, as the loader binds it.
    for (std::size_t i = 0; i < picked.size(); ++i) {
        for (const std::string& needed : all[picked[i]].needed) {
            const auto dep = std::ranges::find_if(all, [&](const Mapped& m) { return file_name_of(m, files) == needed; });
            if (dep == all.end()) { continue; }
            const auto j = static_cast<std::size_t>(dep - all.begin());
            if (taken[j] || is_runtime(*dep, files)) { continue; }
            taken[j] = true;
            picked.push_back(j);
        }
    }
    // The layers it loaded itself at prime: named by the preset (B1), else new
    // since the snapshot and in the provider file's own directory (B2).
    const std::string_view own_directory = directory_of(files.at(self->inside));
    for (std::size_t j = 0; j < all.size(); ++j) {
        const Mapped& m = all[j];
        if (taken[j] || is_runtime(m, files)) { continue; }
        const bool layer = !layers.empty() ? is_named_layer(m, files, layers)
                                           : (before != nullptr && !before->contains(m.base) && !own_directory.empty() &&
                                              directory_of(files.at(m.inside)) == own_directory);
        if (layer) {
            taken[j] = true;
            picked.push_back(j);
        }
    }

    maps.reserve(picked.size());
    handles.reserve(picked.size());
    for (const std::size_t j : picked) {
        const Mapped& m = all[j];
        // A runtime load owns only what it brought in: an object mapped before is a Consumer's
        // too (or already rebound, when one object serves both widths).
        if (before != nullptr && before->contains(m.base)) { continue; }
        if (j == self_index) {
            if (!is_shared_runtime(own->l_name)) { maps.push_back(own); }
            continue;
        }
        pin(m, std::string{files.at(m.inside)}, maps, handles);
    }
    return RebindStatus::Ok;
}

/** @brief The file name an object answers to: its DT_SONAME, else the file name of its path. */
std::string_view object_name(const link_map* m) noexcept {
    if (const char* soname = soname_of(m->l_addr, m->l_ld); soname != nullptr) { return soname; }
    return file_of((m->l_name != nullptr) ? m->l_name : "");
}

/** @brief What scan_needed() looks for: a DT_NEEDED on `name` in an object outside `skip`. */
struct NeededScan {
    std::vector<Addr> skip; /**< load addresses of the object itself and the excluded ones */
    std::string_view name;
    bool found = false;
};

/** @brief `dl_iterate_phdr` callback: whether this object names the one sought in its DT_NEEDED. */
int scan_needed(dl_phdr_info* info, std::size_t /*size*/, void* data) noexcept {
    auto* scan = static_cast<NeededScan*>(data);
    if (std::ranges::find(scan->skip, info->dlpi_addr) != scan->skip.end()) { return 0; }
    const auto* dyn = dynamic_of(info);
    if (dyn == nullptr) { return 0; }
    for_each_needed(info->dlpi_addr, dyn, [scan](const char* needed) { scan->found = scan->found || scan->name == needed; });
    return scan->found ? 1 : 0;
}

/** @brief One exported definition of an owned object, with its GNU hash. */
struct Export {
    const char* name = nullptr;
    uint32_t hash = 0;
};

/** @brief What scan_collision() fills: which exports another object defines too, and those objects' paths. */
struct CollisionScan {
    std::vector<Addr> owned;            /**< load addresses of the owned objects, never probed */
    const std::vector<Export>* exports; /**< the owned exports */
    std::vector<bool> hit;              /**< per export: another object defines it */
    std::vector<std::string> objects;   /**< paths of the other objects that define one */
    const MappedFiles* files;           /**< paths, from the kernel (see Mapped) */
    std::size_t index = 0;              /**< objects visited so far; the main program comes first */
    bool failed = false;                /**< an allocation failed */
};

/** @brief `dl_iterate_phdr` callback: probe one other object for every owned export. */
int scan_collision(dl_phdr_info* info, std::size_t /*size*/, void* data) noexcept {
    auto* scan = static_cast<CollisionScan*>(data);
    const bool main_program = scan->index++ == 0;
    if (std::ranges::find(scan->owned, info->dlpi_addr) != scan->owned.end()) { return 0; }
    const auto* dyn = dynamic_of(info);
    if (dyn == nullptr) { return 0; }
    // Names come from the mapped image and the kernel, never from the loader's heap (see Mapped).
    const std::string_view path = scan->files->at(inside_of(info));
    if (!main_program) { // the main program has no soname
        const char* soname = soname_of(info->dlpi_addr, dyn);
        if (soname != nullptr ? is_shared_runtime(soname) : (path.empty() || is_shared_runtime(std::string{file_of(path)}.c_str()))) {
            return 0;
        }
    }
    const Object o = make_object(info->dlpi_addr, dyn);
    bool any = false;
    for (std::size_t k = 0; k < scan->exports->size(); ++k) {
        const Export& e = (*scan->exports)[k];
        uint32_t sh = 0;
        bool sh_done = false;
        bool hidden = false;
        if (lookup(o, e.name, e.hash, sh, sh_done, hidden) != nullptr) {
            scan->hit[k] = true;
            any = true;
        }
    }
    if (!any) { return 0; }
    try {
        scan->objects.emplace_back(main_program ? std::string_view{"<main program>"} : path);
    } catch (...) { // nothing may unwind through the loader
        scan->failed = true;
        return 1;
    }
    return 0;
}

/** @brief What scan_runtime() fills: every object that defines `__kmpc_fork_call`. */
struct RuntimeScan {
    std::vector<LlvmRuntimeObject> found;
    const MappedFiles* files; /**< paths, from the kernel (see Mapped) */
    uint32_t hash = 0;        /**< GNU hash of `__kmpc_fork_call` */
    Addr page = 0;            /**< the page size */
    std::size_t index = 0;    /**< objects visited so far; the main program comes first */
    bool failed = false;      /**< an allocation failed */
};

constexpr const char* kKmpcFork = "__kmpc_fork_call";

/** @brief `dl_iterate_phdr` callback: record this object when it defines `__kmpc_fork_call`. */
int scan_runtime(dl_phdr_info* info, std::size_t /*size*/, void* data) noexcept {
    auto* scan = static_cast<RuntimeScan*>(data);
    if (scan->index++ == 0) { return 0; } // the main program
    const auto* dyn = dynamic_of(info);
    if (dyn == nullptr) { return 0; }
    const Object o = make_object(info->dlpi_addr, dyn);
    uint32_t sh = 0;
    bool sh_done = false;
    bool hidden = false;
    if (lookup(o, kKmpcFork, scan->hash, sh, sh_done, hidden) == nullptr) { return 0; }
    // Its identity is where dladdr says it is mapped (`dli_fbase`): the page holding its lowest
    // PT_LOAD segment, which is how started_llvm_runtime() and the serving runtime name it too.
    Addr first = ~Addr{0};
    for (int k = 0; std::cmp_less(k, info->dlpi_phnum); ++k) {
        if (info->dlpi_phdr[k].p_type == PT_LOAD) { first = std::min(first, info->dlpi_phdr[k].p_vaddr); }
    }
    if (first == ~Addr{0}) { return 0; }
    try {
        const std::string path{scan->files->at(info->dlpi_addr + first)};
        scan->found.push_back({.path = path, .base = at<const void>(info->dlpi_addr + (first & ~(scan->page - 1)))});
    } catch (...) { // nothing may unwind through the loader
        scan->failed = true;
        return 1;
    }
    return 0;
}

/** @brief What capture_object() fills: each loaded object's load address. */
struct CaptureList {
    std::vector<std::uintptr_t> objects;
    bool failed = false; /**< an allocation failed */
};

/** @brief `dl_iterate_phdr` callback: copy out one loaded object's load address. */
int capture_object(dl_phdr_info* info, std::size_t /*size*/, void* data) noexcept {
    auto* list = static_cast<CaptureList*>(data);
    try {
        list->objects.push_back(info->dlpi_addr);
    } catch (...) { // nothing may unwind through the loader
        list->failed = true;
        return 1;
    }
    return 0;
}

} // namespace

LoadedObjects LoadedObjects::capture() noexcept {
    LoadedObjects out;
    try {
        CaptureList list;
        dl_iterate_phdr(capture_object, &list);
        if (list.failed) { throw std::bad_alloc(); }
        out.objects_ = std::move(list.objects);
        std::ranges::sort(out.objects_);
    } catch (const std::bad_alloc&) { out.objects_.clear(); }
    return out;
}

void OwnedObjects::clear() noexcept {
    for (void* h : handles_) {
        dlclose(h);
    }
    handles_.clear();
    maps_.clear();
}

RebindStatus owned_objects(const LoadedObjects& before, void* handle, std::span<const std::string_view> layers,
                           OwnedObjects& out) noexcept {
    out.clear();
    try {
        const RebindStatus st = collect(handle, &before, layers, out.maps_, out.handles_);
        if (st != RebindStatus::Ok) { out.clear(); }
        return st;
    } catch (const std::bad_alloc&) {
        out.clear();
        return RebindStatus::OutOfMemory;
    }
}

RebindStatus dependency_objects(void* handle, std::span<const std::string_view> layers, OwnedObjects& out) noexcept {
    out.clear();
    try {
        const RebindStatus st = collect(handle, nullptr, layers, out.maps_, out.handles_);
        if (st != RebindStatus::Ok) { out.clear(); }
        return st;
    } catch (const std::bad_alloc&) {
        out.clear();
        return RebindStatus::OutOfMemory;
    }
}

RebindResult rebind(std::span<link_map* const> owned, const RebindOptions& options) noexcept {
    RebindResult result;
    try {
        OwnedSet set;
        result.status = set.init(owned);
        if (result.status != RebindStatus::Ok) { return result; }
        result.counts.objects = set.size();
        for (std::size_t i = 0; i < set.size(); ++i) {
            result.status = walk_object(set, i, options, result.counts);
            if (result.status != RebindStatus::Ok) { return result; }
        }
    } catch (const std::bad_alloc&) { result.status = RebindStatus::OutOfMemory; }
    return result;
}

bool needed_by_other(const link_map* object, std::span<link_map* const> exclude) noexcept {
    if (object == nullptr) { return false; }
    try {
        NeededScan scan{.skip = {object->l_addr}, .name = object_name(object), .found = false};
        for (const link_map* m : exclude) {
            if (m != nullptr) { scan.skip.push_back(m->l_addr); }
        }
        dl_iterate_phdr(scan_needed, &scan);
        return scan.found;
    } catch (const std::bad_alloc&) { return false; }
}

RebindStatus scan_collisions(std::span<link_map* const> owned, CollisionReport& out, std::size_t max_examples) noexcept {
    out = {};
    try {
        std::vector<Export> exports;
        const MappedFiles files;
        CollisionScan scan{.owned = {}, .exports = &exports, .hit = {}, .objects = {}, .files = &files, .index = 0, .failed = false};
        for (const link_map* m : owned) {
            if (m == nullptr) { return RebindStatus::InvalidObject; }
            scan.owned.push_back(m->l_addr);
        }
        // The owned objects are held open by the caller: their tables are read here, outside the loader's lock.
        for (const link_map* m : owned) {
            const Object o = make_object(m->l_addr, m->l_ld);
            if ((o.symtab == nullptr) || (o.strtab == nullptr)) { continue; }
            const uint32_t n = symbol_count(o);
            for (uint32_t i = 1; i < n; ++i) {
                if (is_definition(o, i) != Defined::Yes || ELF64_ST_TYPE(o.symtab[i].st_info) == STT_TLS) { continue; }
                const char* name = o.strtab + o.symtab[i].st_name;
                exports.push_back({.name = name, .hash = gnu_hash(name)});
            }
        }
        scan.hit.assign(exports.size(), false);
        // Every other object is probed inside the callback, while the loader keeps it mapped.
        dl_iterate_phdr(scan_collision, &scan);
        if (scan.failed) { throw std::bad_alloc(); }
        for (std::size_t k = 0; k < exports.size(); ++k) {
            if (!scan.hit[k]) { continue; }
            ++out.names;
            if (out.examples.size() < max_examples) { out.examples.emplace_back(exports[k].name); }
        }
        out.objects = std::move(scan.objects);
    } catch (const std::bad_alloc&) {
        out = {};
        return RebindStatus::OutOfMemory;
    }
    return RebindStatus::Ok;
}

std::vector<LlvmRuntimeObject> mapped_llvm_runtimes() noexcept {
    try {
        const MappedFiles files;
        RuntimeScan scan{
            .found = {},
            .files = &files,
            .hash = gnu_hash(kKmpcFork),
            .page = static_cast<Addr>(sysconf(_SC_PAGESIZE)),
            .index = 0,
            .failed = false,
        };
        dl_iterate_phdr(scan_runtime, &scan);
        if (!scan.failed) { return std::move(scan.found); }
    } catch (const std::bad_alloc&) { // NOLINT(bugprone-empty-catch): an allocation failure reads as "none found"
    }
    return {};
}

namespace {

/** @brief The registration record a started runtime wrote, or empty. */
std::string registration_record() {
    const std::string key = "__KMP_REGISTERED_LIB_" + std::to_string(getpid()) + "_" + std::to_string(getuid());
    // The runtime's own registration record, not configuration.
    // NOLINTNEXTLINE(concurrency-mt-unsafe): a read-only lookup; the runtime writes the record through setenv itself
    if (const char* env = std::getenv(key.c_str()); env != nullptr && *env != 0) { return env; } // BLASIUS_ALLOW_GETENV: not configuration
    std::ifstream shm("/dev/shm/" + key);
    std::string record;
    if (shm && std::getline(shm, record, '\0')) { return record; }
    return {};
}

} // namespace

std::optional<LlvmRuntimeObject> started_llvm_runtime(const std::vector<LlvmRuntimeObject>& among) noexcept {
    try {
        return runtime_of_record(registration_record(), among);
    } catch (const std::bad_alloc&) { return std::nullopt; }
}

#else // !BLASIUS_ELF_REBIND

LoadedObjects LoadedObjects::capture() noexcept { return {}; }

void OwnedObjects::clear() noexcept { // nothing is ever opened here
    handles_.clear();
    maps_.clear();
}

RebindStatus owned_objects(const LoadedObjects&, void*, std::span<const std::string_view>, OwnedObjects& out) noexcept {
    out.clear();
    return RebindStatus::Unsupported;
}

RebindResult rebind(std::span<link_map* const>, const RebindOptions&) noexcept { return {RebindStatus::Unsupported, {}}; }

RebindStatus dependency_objects(void*, std::span<const std::string_view>, OwnedObjects& out) noexcept {
    out.clear();
    return RebindStatus::Unsupported;
}

bool needed_by_other(const link_map*, std::span<link_map* const>) noexcept { return false; }

RebindStatus scan_collisions(std::span<link_map* const>, CollisionReport& out, std::size_t) noexcept {
    out = {};
    return RebindStatus::Unsupported;
}

#ifndef __APPLE__ // macho_runtime.cpp has macOS's
std::vector<LlvmRuntimeObject> mapped_llvm_runtimes() noexcept { return {}; }

std::optional<LlvmRuntimeObject> started_llvm_runtime(const std::vector<LlvmRuntimeObject>&) noexcept { return std::nullopt; }
#endif

#endif

std::optional<LlvmRuntimeObject> runtime_of_record([[maybe_unused]] const std::string& record,
                                                   [[maybe_unused]] const std::vector<LlvmRuntimeObject>& among) noexcept {
#ifndef _WIN32
    try {
        char* end = nullptr;
        const unsigned long long address = std::strtoull(record.c_str(), &end, 16);
        if (end == record.c_str() || address == 0) { return std::nullopt; }
        Dl_info info{};
        // NOLINTNEXTLINE(performance-no-int-to-ptr): the runtime's record is text; the address in it is the only form it is given in
        const auto* where = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(address));
        if (dladdr(where, &info) == 0) { return std::nullopt; }
        for (const auto& runtime : among) {
            if (runtime.base == info.dli_fbase) { return runtime; }
        }
    } catch (const std::bad_alloc&) { // NOLINT(bugprone-empty-catch): an allocation failure reads as "no record"
    }
#endif
    return std::nullopt;
}

} // namespace blasius::isolation
