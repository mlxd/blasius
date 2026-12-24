// SPDX-License-Identifier: Apache-2.0
/**
 * @file lapacke_pinned.cpp
 * @brief The pool of pinned Adapter entries (lapacke_route.hpp):
 *        what a spec or named lookup returns for a LAPACKE
 *        routine served through the Adapter, so that the pointer stays pinned
 *        to the provider looked up in (ADR 0005), where the composite entry
 *        follows the Active provider.
 *
 * The slot table has room for kPinSlotCap (64) slots per width
 * (lapacke_pinned.hpp). The compiled-in slots take 0...K-1, K being
 * BLASIUS_ADAPTER_PIN_SLOTS (build_config.hpp); each one's entries are compiled in a
 * translation unit of its own (lapacke_pinned_slot.hpp), and this one
 * only refers to them. Slots past K are added at run time by pin
 * libraries (the `adapter_pin_libs` field, pin_library_abi.h):
 * when a lookup finds no free slot, the next
 * configured library is opened, checked against this build, and its
 * slot takes the next number. A static pin archive linked into the
 * program registers itself without any of that: each pin object puts a
 * descriptor in the linker section BLASIUS_PIN_SECTION, and the first
 * lookup that needs a slot walks it (ADR 0003).
 *
 * Compiled only when the Adapter is built (BLASIUS_FORTRAN_ADAPTERS);
 * lapacke_route_none.cpp stands in otherwise.
 */
#include "lapacke_pinned.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "blasius/blasius_config.h"
#include "build_config.hpp"
#include "configuration.hpp"
#include "dispatch_table.hpp"
#include "dynamic_loader.hpp"
#include "lapacke_adapter.hpp"
#include "lapacke_route.hpp"
#include "logging.hpp"
#include "pin_library_abi.h"

#ifdef BLASIUS_PIN_SECTION
// The bounds of the section the static pin archives put their descriptors in: the linker defines
// them for a section whose name is a C identifier. Weak, so that a program with no static pin
// archive sees null, and hidden, so that they bind only inside the one linked object (a shared
// libblasius never sees a program's section, which is why static registration needs a static one).
extern "C" {
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables): the names are the linker's
extern const blasius_pin_library* const __start_blasius_pins[] __attribute__((weak, visibility("hidden")));
extern const blasius_pin_library* const __stop_blasius_pins[] __attribute__((weak, visibility("hidden")));
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
}
#endif

namespace blasius::detail {

namespace lpk = blasius::lapacke_adapter;

namespace {

/**
 * @brief The descriptors of the static pin archives linked into this program, in link order.
 *
 * Empty where there is no section to walk: no static archive linked, a shared libblasius, or a
 * platform whose variant is not written yet (Mach-O).
 */
std::span<const blasius_pin_library* const> staticPinArchives() noexcept {
#ifdef BLASIUS_PIN_SECTION
    if (static_cast<const void*>(__start_blasius_pins) != nullptr) { return {__start_blasius_pins, __stop_blasius_pins}; }
#endif
    return {};
}

/** @brief Compiled-in slots: 0...kCompiledSlots-1 of the slot table. */
constexpr std::size_t kCompiledSlots = build::kAdapterPinSlots;
static_assert(kCompiledSlots <= kPinSlotCap, "BLASIUS_ADAPTER_PIN_SLOTS is at most 64");

/**
 * @brief The Fortran table each slot is pinned to, per width (slotIndex); null while the slot is
 *        free.
 *
 * Written once under the pool's mutex when a slot is assigned, and read by every call through a
 * pinned entry. Constant- initialised and trivially destructible, so a pinned entry called during
 * static destruction still finds it.
 */
constinit std::array<std::array<std::atomic<const lpk::FortranTable*>, kPinSlotCap>, 2> g_pinned{};

/**
 * @brief Slots assigned per width (slotIndex): changed under the pool's mutex with g_pinned, and
 *        read without it by blasius_get_build_info, so that a read never waits on a lookup and
 *        always sees a count some moment had.
 */
constinit std::array<std::atomic<int>, 2> g_used{};

/**
 * @brief A compiled-in slot's entries, or null where the slot has none (past the compiled-in
 *        slots).
 */
using SlotEntriesFn = const PinnedSlotEntries& (*)();

/** @brief Whether this is a static libblasius, which ignores `adapter_pin_libs` (ADR 0005). */
constexpr bool kStaticBuild = build::kStaticBuild;

/** @brief The entry-table getter of every compiled-in pin slot, by slot number. */
template <std::size_t... Slot>
constexpr std::array<SlotEntriesFn, kPinSlotCap> compiledSlots(std::index_sequence<Slot...> /*slots*/) {
    return {&pinnedSlotEntries<Slot>...};
}

/**
 * @brief A slot's identity besides its width: (resolved library path, Fortran Symbol mangling,
 *        Fortran return convention).
 *
 * Guarded by Pool::mtx.
 */
struct Identity {
    std::string path;
    config::FortranMangling mangling;
    config::FortranReturns returns{config::FortranReturns::Gnu};

    friend bool operator==(const Identity&, const Identity&) = default;
};

/** @brief Which provider holds each pin slot, per width. */
struct Pool {
    std::mutex mtx;
    std::array<SlotEntriesFn, kPinSlotCap> entries{compiledSlots(std::make_index_sequence<kCompiledSlots>{})};
    /** @brief The entries of the slots pin libraries added, by slot number: null before them. */
    std::array<const PinnedSlotEntries*, kPinSlotCap> registered_entries{};
    std::array<std::array<Identity, kPinSlotCap>, 2> identity;
    int limit{static_cast<int>(kPinSlotCap)}; /**< test hook: compiled-in slots that may be assigned */
    std::size_t cap{kPinSlotCap};             /**< test hook: slots the table may hold, compiled-in and registered together */
    bool treat_as_static{false};              /**< test hook: behave as a static libblasius */
    std::size_t registered{0};                /**< slots added at run time: numbers kCompiledSlots... */
    std::vector<std::string> tried;           /**< pin library paths already opened or refused: each is tried once */
    bool static_warned{false};
    bool static_walked{false}; /**< the static pin archives have been registered (or refused): the section is walked once */
    std::vector<std::unique_ptr<DLMgr>> libraries; /**< the accepted libraries' handles; never closed */

    /** @brief Whether slot `s` has entries, compiled in or registered. */
    [[nodiscard]] bool hasEntries(std::size_t s) const { return entries[s] != nullptr || registered_entries[s] != nullptr; }

    /** @brief Slots that may be assigned: the compiled-in ones under the limit, and every registered one. */
    [[nodiscard]] int assignable() const {
        const auto compiled = std::count_if(entries.begin(), entries.end(), [](SlotEntriesFn f) { return f != nullptr; });
        return std::min(limit, static_cast<int>(compiled)) + static_cast<int>(registered);
    }

    /** @brief Whether the slot table can take one more registered slot. */
    [[nodiscard]] bool canGrow() const { return kCompiledSlots + registered < std::min(cap, kPinSlotCap); }
};

/** @brief The process-wide pool; never destroyed. */
Pool& pool() {
    // Leaked on purpose, like the process-wide DispatchTable: a lookup may run
    // from another static destructor.
    static auto* p = new Pool;
    return *p;
}

/**
 * @brief The slot of `table`'s identity at width index `w`, assigning a free one on its first
 *        lookup; -1 when none is free.
 *
 * Called with the pool locked.
 */
int slotFor(Pool& p, std::size_t w, const lpk::FortranTable& table, const std::string& path) {
    const Identity wanted{.path = path, .mangling = table.mangling(), .returns = table.returns()};
    int free_slot = -1;
    int rank = 0; // compiled-in slots before `s`; the first `limit` of them may be assigned
    for (std::size_t s = 0; s < kPinSlotCap; ++s) {
        const bool has_entries = p.hasEntries(s);
        const bool assignable = has_entries && (p.registered_entries[s] != nullptr || rank < p.limit);
        rank += p.entries[s] != nullptr ? 1 : 0;
        if (g_pinned[w][s].load(std::memory_order_relaxed) == nullptr) {
            if (assignable && free_slot < 0) { free_slot = static_cast<int>(s); }
            continue;
        }
        if (p.identity[w][s] == wanted) { return static_cast<int>(s); }
    }
    if (free_slot >= 0) {
        const auto s = static_cast<std::size_t>(free_slot);
        p.identity[w][s] = wanted;
        // Published before any pointer to the slot's entries is handed out.
        g_pinned[w][s].store(&table, std::memory_order_release);
        g_used[w].fetch_add(1, std::memory_order_relaxed);
    }
    return free_slot;
}

/** @brief What a pin library reports when it does not match this build, naming both. */
std::string mismatch(const std::string& what, const blasius_pin_library& lib) {
    return what + " skipped: it was built from BLASius " + std::string(lib.version != nullptr ? lib.version : "?") +
        " with generated tables " + std::string(lib.table_hash != nullptr ? lib.table_hash : "?") + ", but this libblasius is " +
        build::kVersion + " with generated tables " + build::kPinTableHash + " (a pin library must come from the exact same build)";
}

/** @brief The host a pin library calls back through: pinEnter() and the Adapter's table restore. */
blasius_pin_target hostEnter(std::size_t w, std::size_t slot, std::size_t routine) {
    const auto target = pinEnter(w, slot, static_cast<DenseRoutine>(routine));
    return {.fn = target.fn, .previous = target.previous};
}
void hostLeave(std::size_t w, const void* previous) {
    lpk::restoreTable(w == 0 ? config::IndexWidth::LP64 : config::IndexWidth::ILP64, static_cast<const lpk::FortranTable*>(previous));
}
constexpr blasius_pin_host kHost{.enter = &hostEnter, .leave = &hostLeave};

/**
 * @brief Check a pin library or static pin archive against this build and, if it matches, give it
 *        the next slot number; false, with a Warning in `notes`, when it is skipped.
 *
 * Called with the pool locked and canGrow(). The check is the same for both routes: the full
 * version and the table hash must equal this libblasius's own, and the code must be its own copy.
 *
 * @param what How a Warning names it: `pin library '<path>'` or `static pin archive #<n>`.
 */
bool acceptLibrary(Pool& p, const std::string& what, const blasius_pin_library& lib, std::vector<std::string>& notes) {
    // version and table_hash are the first two members of blasius_pin_library and never move
    // (pin_library_abi.h), so they are readable whatever else differs.
    if (lib.version == nullptr || lib.table_hash == nullptr || std::string_view{lib.version} != build::kVersion ||
        std::string_view{lib.table_hash} != build::kPinTableHash) {
        notes.push_back(mismatch(what, lib));
        return false;
    }
    const auto* const code = static_cast<const PinnedSlotEntries*>(lib.entries());
    if (std::ranges::find(p.registered_entries, code) != p.registered_entries.end()) {
        // Two static pin archives share one copy of the per-slot code, so the second would take over the
        // first one's slot rather than add its own.
        notes.push_back(what +
                        " skipped: it holds the same entries as a pin library already added (a program links one static pin archive)");
        return false;
    }
    const std::size_t slot = kCompiledSlots + p.registered;
    lib.attach(&kHost, slot);
    p.registered_entries[slot] = code;
    ++p.registered;
    return true;
}

/**
 * @brief Open pin library `path`, check it against this build and, if it matches, add its slot as
 *        the next number; false, with a Warning in `notes`, when it is skipped.
 *
 * Called with the pool locked and canGrow(): the library is not opened for a full pool.
 */
bool registerLibrary(Pool& p, const std::string& path, std::vector<std::string>& notes) {
    auto mgr = std::make_unique<DLMgr>();
    if (mgr->loadLibrary(path.c_str()) == nullptr) {
        notes.push_back("pin library '" + path + "' skipped: it could not be opened: " + mgr->lastError());
        return false;
    }
    const auto describe = reinterpret_cast<blasius_pin_library_fn>(mgr->loadFunc(BLASIUS_PIN_LIBRARY_SYMBOL));
    const blasius_pin_library* lib = describe != nullptr ? describe() : nullptr;
    if (lib == nullptr) {
        notes.push_back("pin library '" + path + "' skipped: it has no " + BLASIUS_PIN_LIBRARY_SYMBOL +
                        " symbol, so it is not a pin library");
        return false;
    }
    if (!acceptLibrary(p, "pin library '" + path + "'", *lib, notes)) { return false; }
    p.libraries.push_back(std::move(mgr));
    return true;
}

/**
 * @brief Register the static pin archives linked into the program, in link order, as the next slot
 *        numbers; once, at the first lookup that needs a slot.
 *
 * Called with the pool locked. They need no `dlopen` and no configuration, and they go before the
 * runtime pin libraries. Those past the cap are left, as for a runtime library.
 */
void registerStatic(Pool& p, std::vector<std::string>& notes) {
    if (std::exchange(p.static_walked, true)) { return; }
    std::size_t n = 0;
    for (const blasius_pin_library* lib : staticPinArchives()) {
        ++n;
        if (!p.canGrow()) { break; }
        if (lib != nullptr) { acceptLibrary(p, "static pin archive #" + std::to_string(n), *lib, notes); }
    }
}

/**
 * @brief Add slots from the configured pin libraries, in order, until `slotFor` finds a free one
 *        or no untried library or room is left; -1 when none.
 *
 * Called with the pool locked. A library is tried once, whatever the outcome, and the field adds
 * to the compiled-in slots and never removes them.
 */
int growFor(Pool& p, std::size_t w, const lpk::FortranTable& table, const std::string& path, const std::vector<std::string>& libs,
            std::vector<std::string>& notes) {
    registerStatic(p, notes);
    if (const int s = slotFor(p, w, table, path); s >= 0) { return s; }
    if (libs.empty()) { return -1; }
    if (kStaticBuild || p.treat_as_static) {
        if (!p.static_warned) {
            p.static_warned = true;
            notes.emplace_back("adapter_pin_libs is ignored: this is a static libblasius, which adds no pinned Adapter entry slots at run "
                               "time (all its slots "
                               "are compiled in)");
        }
        return -1;
    }
    for (const auto& lib : libs) {
        if (!p.canGrow()) { break; }
        if (std::ranges::find(p.tried, lib) != p.tried.end()) { continue; }
        p.tried.push_back(lib);
        if (registerLibrary(p, lib, notes)) { return slotFor(p, w, table, path); }
    }
    return -1;
}

} // namespace

PinnedTarget pinEnter(std::size_t w, std::size_t slot, DenseRoutine routine) noexcept {
    const lpk::FortranTable* table = g_pinned[w][slot].load(std::memory_order_acquire);
    return {
        .fn = adapterEntry(w == 0 ? config::IndexWidth::LP64 : config::IndexWidth::ILP64, routine),
        .previous = lpk::bindTable(*table),
    };
}

int adapterPinSlots() noexcept { return static_cast<int>(kCompiledSlots); }

int adapterPinSlotCapacity() noexcept { return static_cast<int>(kPinSlotCap); }

PinnedLookup pinnedEntry(const lpk::FortranTable& table, const std::string& path, DenseRoutine routine) {
    const auto w = slotIndex(table.width());
    auto& p = pool();
    int slot = -1;
    int limit = 0;
    bool grow = false;
    SlotEntriesFn compiled = nullptr;
    const PinnedSlotEntries* added = nullptr;
    {
        const std::scoped_lock lk(p.mtx);
        slot = slotFor(p, w, table, path);
        grow = slot < 0 && (p.canGrow() || !p.static_walked || kStaticBuild || p.treat_as_static);
    }
    std::vector<std::string> notes;
    if (grow) {
        // No free slot: the configured pin libraries may add one. The field is read without the
        // pool locked (it takes the resolver's lock), and the libraries are opened with it locked,
        // so two lookups never load one twice.
        const auto libs = Configuration::instance().resolver().process_view().adapter_pin_libs.value;
        const std::scoped_lock lk(p.mtx);
        slot = slotFor(p, w, table, path); // another thread may have added one meanwhile
        if (slot < 0) { slot = growFor(p, w, table, path, libs, notes); }
    }
    {
        const std::scoped_lock lk(p.mtx);
        limit = p.assignable();
        if (slot >= 0) {
            compiled = p.entries[static_cast<std::size_t>(slot)];
            added = p.registered_entries[static_cast<std::size_t>(slot)];
        }
    }
    // After the pool is unlocked: a log sink may call back into a lookup.
    for (const auto& note : notes) {
        blasius::log(LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_CONFIG_IGNORED}, note);
    }
    if (compiled == nullptr && added == nullptr) { return {.fn = nullptr, .limit = limit}; }
    const PinnedSlotEntries& entries = added != nullptr ? *added : compiled();
    return {.fn = entries[w][static_cast<std::size_t>(routine)], .limit = limit};
}

void releasePinned(const lpk::FortranTable& table) noexcept {
    auto& p = pool();
    const std::scoped_lock lk(p.mtx);
    for (std::size_t w = 0; w < 2; ++w) {
        for (std::size_t s = 0; s < kPinSlotCap; ++s) {
            if (g_pinned[w][s].load(std::memory_order_relaxed) == &table) {
                g_pinned[w][s].store(nullptr, std::memory_order_relaxed);
                p.identity[w][s] = {};
                g_used[w].fetch_sub(1, std::memory_order_relaxed);
            }
        }
    }
}

int adapterPinSlotsUsed(config::IndexWidth width) noexcept { return g_used[slotIndex(width)].load(std::memory_order_relaxed); }

void setAdapterPinCap(int cap) {
    auto& p = pool();
    const std::scoped_lock lk(p.mtx);
    p.cap = cap < 0 || std::cmp_greater(cap, kPinSlotCap) ? kPinSlotCap : static_cast<std::size_t>(cap);
}

void setAdapterPinLibsIgnored(bool ignored) {
    auto& p = pool();
    const std::scoped_lock lk(p.mtx);
    p.treat_as_static = ignored;
}

const char* adapterPinTableHash() noexcept { return build::kPinTableHash; }

void setAdapterPinLimit(int limit) {
    auto& p = pool();
    const std::scoped_lock lk(p.mtx);
    constexpr int kAll = static_cast<int>(kPinSlotCap);
    p.limit = limit < 0 || limit > kAll ? kAll : limit;
}

} // namespace blasius::detail
