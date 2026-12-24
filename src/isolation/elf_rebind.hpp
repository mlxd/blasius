// SPDX-License-Identifier: Apache-2.0
/**
 * @file elf_rebind.hpp
 * @brief Targeted rebinding of a provider's relocations on ELF (ADR 0001).
 *
 *        A provider opened with RTLD_LOCAL still resolves its own by-name
 *        references against global scope first, so another object defining
 *        the same name captures them. Rebinding repairs that after the load:
 *        every JUMP_SLOT / GLOB_DAT / ABS64 relocation in the owned objects
 *        (what BLASius can prove is the provider's: owned_objects()) that
 *        resolved outside them is
 *        repointed at an owned definition of the same name, when one exists.
 *
 *        - Lookup is one hash probe per (relocation, owned object) in that
 *          object's own DT_GNU_HASH table (DT_HASH as fallback); "inside" is a
 *          binary search over the owned objects' sorted load spans. dlsym runs
 *          only to resolve STT_GNU_IFUNC definitions.
 *        - Any owned definition counts, weak and STB_GNU_UNIQUE included.
 *          TLS is never rebound. A definition whose only version is hidden is
 *          skipped, as dlsym skips it.
 *        - RELRO pages are made writable for the writes and read-only again
 *          afterwards. Failures return a status; nothing aborts.
 *
 *        - Walks of the loaded objects read only what dl_iterate_phdr
 *          reports (load addresses, program headers and the mapped images,
 *          inside the callback, which runs under the loader's lock), paths
 *          from the kernel (`/proc/self/maps`), and the link_maps of objects
 *          BLASius holds open (OwnedObjects). They never follow the loader's
 *          link_map list or read its heap (names, nodes), which another
 *          thread's dlclose can free.
 *
 *        Linux/glibc on x86_64 and aarch64 only. Elsewhere every entry point
 *        returns RebindStatus::Unsupported.
 */
#ifndef BLASIUS_ISOLATION_ELF_REBIND_HPP
#define BLASIUS_ISOLATION_ELF_REBIND_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct link_map;

namespace blasius::isolation {

/**
 * @brief Outcome of a rebinding step.
 *
 * Anything but Ok is a Swap prepare failure.
 */
enum class RebindStatus : std::uint8_t {
    Ok,            /**< every step done; for rebind(), every rewrite written */
    Unsupported,   /**< not an ELF platform this module handles */
    InvalidObject, /**< null handle/object, or an object without dynamic info */
    ProtectFailed, /**< mprotect refused to lift RELRO; nothing more written */
    RestoreFailed, /**< writes done, but RELRO could not be made read-only again */
    OutOfMemory,   /**< an allocation for the walk's bookkeeping failed */
};

/** @brief Human-readable name for a RebindStatus value. */
const char* to_string(RebindStatus s) noexcept;

/**
 * @brief What a walk saw and did.
 *
 * Counts are per relocation.
 */
struct RebindCounts {
    std::size_t objects = 0;           /**< owned objects walked */
    std::size_t relocations = 0;       /**< JUMP_SLOT/GLOB_DAT/ABS64 with a symbol */
    std::size_t outside = 0;           /**< of those, bound outside the owned set (or an unresolved lazy slot) */
    std::size_t rebound_functions = 0; /**< slots repointed at an owned function (incl. IFUNC) */
    std::size_t rebound_data = 0;      /**< slots repointed at owned data */
    std::size_t skipped = 0;           /**< an owned object has the name, but the slot was left alone
                                            (TLS, hidden-only version, IFUNC unresolved, slot not writable) */
};

/** @brief One slot the walk changed (or would change, on a dry run). */
struct Rewrite {
    const link_map* object = nullptr; /**< owned object holding the slot */
    std::uintptr_t slot = 0;          /**< address of the slot */
    std::uintptr_t old_value = 0;     /**< the slot's value before: the outside definition */
    std::uintptr_t new_value = 0;     /**< the owned definition the slot now holds */
    const char* name = nullptr;       /**< symbol name, in the object's string table */
    bool function = false;            /**< STT_FUNC / STT_GNU_IFUNC, else data */
};

/** @brief How rebind() runs: for real or as a dry run, and whether it records each rewrite. */
struct RebindOptions {
    bool write = true;                      /**< false: dry run, nothing is written or protected */
    std::vector<Rewrite>* record = nullptr; /**< when set, every (planned) rewrite is appended */
};

/** @brief rebind()'s outcome: its status, and the counts up to the point it stopped. */
struct RebindResult {
    RebindStatus status = RebindStatus::Ok;
    RebindCounts counts{};
};

/**
 * @brief The objects mapped at one point in time, by load address.
 *
 *        Capture one before the dlopen whose objects are to be rebound: a
 *        runtime load owns only objects it brought in (owned_objects()).
 *
 *        Read through dl_iterate_phdr's own fields only, never by following
 *        the loader's link_map list: another thread's dlclose can free a node
 *        of that list at any time. An object unloaded and
 *        loaded again at the same address in between counts as mapped before;
 *        that is never the provider's own load, which holds its objects.
 */
class LoadedObjects {
  public:
    /** @brief Snapshot of every object in the default namespace. */
    static LoadedObjects capture() noexcept;

    /** @brief Whether an object was mapped at load address @p base when this snapshot was taken. */
    [[nodiscard]] bool contains(std::uintptr_t base) const noexcept;
    /** @brief The number of objects in the snapshot. */
    [[nodiscard]] std::size_t size() const noexcept { return objects_.size(); }

  private:
    std::vector<std::uintptr_t> objects_; /**< `dlpi_addr` of each object, sorted */
};

/**
 * @brief An owned set, each object held open while BLASius reads and writes it.
 *
 *        Every object but the provider's own (which the caller holds, `RTLD_NODELETE`) is
 *        opened here with `RTLD_NOLOAD | RTLD_NODELETE`. The handle pins the object while this
 *        set lives, so no other thread's dlclose can unmap it under rebind(), and its link_map
 *        is then one BLASius holds open, which is what makes reading it race-free.
 *        `RTLD_NODELETE` keeps it mapped after the handle is closed:
 *        rebind() writes references between owned objects that the loader does not track, so
 *        an owned object unloaded before the others would leave their slots pointing at
 *        unmapped memory. For most owned objects that adds nothing: the provider is
 *        `RTLD_NODELETE` for the life of the process, its DT_NEEDED closure stays with it, and
 *        MKL never closes its layers. The handles are closed when the set is destroyed or
 *        cleared.
 */
class OwnedObjects {
  public:
    OwnedObjects() = default;
    OwnedObjects(const OwnedObjects&) = delete;
    OwnedObjects& operator=(const OwnedObjects&) = delete;
    OwnedObjects(OwnedObjects&& other) noexcept;
    OwnedObjects& operator=(OwnedObjects&& other) noexcept;
    ~OwnedObjects();

    /** @brief The owned objects, in lookup order. */
    [[nodiscard]] std::span<link_map* const> objects() const noexcept { return maps_; }
    /** @brief The number of owned objects. */
    [[nodiscard]] std::size_t size() const noexcept { return maps_.size(); }
    /** @brief Whether the set is empty. */
    [[nodiscard]] bool empty() const noexcept { return maps_.empty(); }
    /** @brief Close every handle this set opened and empty it. */
    void clear() noexcept;

  private:
    friend RebindStatus owned_objects(const LoadedObjects& before, void* handle, std::span<const std::string_view> layers,
                                      OwnedObjects& out) noexcept;
    friend RebindStatus dependency_objects(void* handle, std::span<const std::string_view> layers, OwnedObjects& out) noexcept;
    std::vector<link_map*> maps_;
    std::vector<void*> handles_; /**< the NOLOAD handles this set opened */
};

/**
 * @brief The owned set of a provider BLASius loaded at run time: what BLASius can prove is the
 *        provider's (ADR 0001).
 *
 *        - The provider's own object (@p handle) and its DT_NEEDED closure, each name resolved
 *          the way the loader resolves it.
 *        - The layers it loaded itself at prime. When @p layers is not empty (the preset names
 *          the provider's layer files: MKL), a layer is a loaded object whose file name matches
 *          one of them (shell globs, `libmkl_core.so*`; the name is its DT_SONAME, or its
 *          file name when it has none). Otherwise it is an object new since @p before whose
 *          file is in the provider file's own directory (as the loader records it,
 *          `RTLD_DI_ORIGIN`).
 *        - Minus anything mapped before @p before was captured (not this load's), and minus
 *          the shared runtime (C library, libm, libgcc_s, libstdc++, the OpenMP runtimes, the
 *          vDSO, ...), whose slots must keep resolving to the process's allocator and runtime.
 *
 *        A library another thread loads or unloads meanwhile is not owned, unless it sits in
 *        the provider's directory and the preset names no layers (an accepted
 *        edge). The handle's own object comes first, then the closure breadth
 *        first, then the layers in load order: that is the lookup order rebind() uses.
 * @param before The snapshot taken before the provider was opened.
 * @param handle The provider's handle, held open by the caller.
 * @param layers The preset's layer file names; empty when it names none or there is no preset.
 * @param[out] out The owned set, each object pinned (OwnedObjects).
 */
RebindStatus owned_objects(const LoadedObjects& before, void* handle, std::span<const std::string_view> layers, OwnedObjects& out) noexcept;

/**
 * @brief The owned set of a provider that was mapped before BLASius opened it (dynamic link, a
 *        preload, or a load elsewhere): @p handle's own object, its DT_NEEDED closure, then the
 *        loaded objects @p layers names, minus the shared runtime.
 *
 *        There is no snapshot to tell this provider's new objects apart, so with no @p layers
 *        only the closure is owned.
 */
RebindStatus dependency_objects(void* handle, std::span<const std::string_view> layers, OwnedObjects& out) noexcept;

/**
 * @brief Rebind the relocations of @p owned that resolved outside @p owned.
 *
 *        @p owned is in lookup order: for each name, the first owned object
 *        that defines it wins. A failure may leave earlier objects rewritten;
 *        they are unpublished provider objects, so Swap prepare just fails.
 */
RebindResult rebind(std::span<link_map* const> owned, const RebindOptions& options = {}) noexcept;

/**
 * @brief Whether a loaded object outside @p exclude names @p object in its
 *        DT_NEEDED: the object is a dependency of a Consumer, not only a
 *        runtime load.
 *
 *        @p object and @p exclude are held open by the caller (an OwnedObjects);
 *        the other objects are read inside dl_iterate_phdr.
 */
bool needed_by_other(const link_map* object, std::span<link_map* const> exclude) noexcept;

/** @brief Exports of an owned set that other loaded objects define too. */
struct CollisionReport {
    std::size_t names = 0;             /**< distinct colliding names */
    std::vector<std::string> examples; /**< the first few colliding names */
    std::vector<std::string> objects;  /**< paths of the other objects that define them */
};

/**
 * @brief Scan the exports of @p owned against every other loaded object that
 *        can be in global scope (the main program and every non-runtime
 *        object): one hash probe per (export, other object).
 *
 *        @p owned is held open by the caller (an OwnedObjects). The other
 *        objects are probed inside dl_iterate_phdr, so none is unmapped
 *        while it is read.
 */
RebindStatus scan_collisions(std::span<link_map* const> owned, CollisionReport& out, std::size_t max_examples = 8) noexcept;

/**
 * @brief One LLVM-family OpenMP runtime object: an object that defines `__kmpc_fork_call`.
 *
 * LLVM `libomp` and Intel `libiomp5` both do, and share the `__kmpc_*` ABI; `libgomp` does not.
 * Two distinct objects that both start abort with `OMP: Error #15`, so at most one may serve
 * providers. The object is identified by where it is
 * mapped, never by its file name: AOCL ships a renamed copy (`libomp-<hash>.so`), and two copies of
 * one file are two runtimes.
 */
struct LlvmRuntimeObject {
    std::string path;           /**< from the kernel (`/proc/self/maps`), symbolic links resolved */
    const void* base = nullptr; /**< where it is mapped (its first page, `dli_fbase`): the object's identity */
};

/**
 * @brief Every object mapped in the default namespace that defines `__kmpc_fork_call`.
 * @details Linux: one hash probe per mapped object, inside dl_iterate_phdr, no dlopen. macOS: one
 *          dlsym per loaded image outside the system's directories. Empty elsewhere.
 */
std::vector<LlvmRuntimeObject> mapped_llvm_runtimes() noexcept;

/**
 * @brief The LLVM-family runtime that has started in this process, if one has.
 * @details A runtime registers itself in the process when it first starts, so that a second copy
 *          can find it and abort (`OMP: Error #15`). The record is a string
 *          `<address>-<magic>-<name>` in the environment variable `__KMP_REGISTERED_LIB_<pid>_<uid>`
 *          or, where the runtime keeps it in shared memory (Linux), in `/dev/shm/` under the same
 *          name (macOS: a file in `/tmp`, and no `_<uid>` in either name). `<address>` lies inside the runtime object, so it names which
 * one started. Reading the record starts nothing, unlike any `omp_*` query, which initialises the runtime it asks.
 *
 *          A runtime that has only been mapped has written no record, which is how a mapped but
 *          idle runtime (AOCL's `libomp` when its calls were captured by `libiomp5`) stays out of
 *          the way.
 * @param among The LLVM-family runtime objects to match the record's address against, from
 *              mapped_llvm_runtimes().
 * @return The started object, or nullopt when no record is readable or it names none of @p among.
 */
std::optional<LlvmRuntimeObject> started_llvm_runtime(const std::vector<LlvmRuntimeObject>& among) noexcept;

/**
 * @brief The runtime of @p among that the address at the start of a registration record lies in.
 * @param record The record's text, `<address>-<magic>-<name>`; empty for none.
 * @param among The LLVM-family runtime objects to match against.
 * @return That object, or nullopt.
 */
std::optional<LlvmRuntimeObject> runtime_of_record(const std::string& record, const std::vector<LlvmRuntimeObject>& among) noexcept;

} // namespace blasius::isolation

#endif // BLASIUS_ISOLATION_ELF_REBIND_HPP
