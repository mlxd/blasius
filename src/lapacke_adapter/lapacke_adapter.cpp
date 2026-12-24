// SPDX-License-Identifier: Apache-2.0
/**
 * @file lapacke_adapter.cpp
 * @brief LAPACKE Adapter runtime: FortranTable, the per-thread BoundTable, and
 *        the dispatch from a LAPACKE name to its compiled netlib wrapper.
 *
 * A FortranTable has one slot per Fortran routine (LAPACK first, then the BLAS
 * routines the CBLAS Adapter calls). Slots are resolved lazily through the
 * table's Resolver and are immutable once filled: two threads that both miss a
 * slot may both resolve it, but the first store wins (a compare-exchange) and
 * the slot never changes afterwards. The thunks
 * (fortran_thunks.c) call boundSymbol(), which reads the table bound to the
 * calling thread for the duration of one LAPACKE call.
 *
 * @see lapacke_adapter.hpp for the module's contract.
 */
#include "lapacke_adapter.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <dlfcn.h>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "blasius_lpk_abi.h"
#include "cblas_adapter/generated/fortran_blas.hpp"
#include "generated/fortran_names.hpp"
#include "logging.hpp"

namespace blasius::lapacke_adapter {
namespace {

/** @brief Fortran routine names in slot order (sorted, so searchable), generated. */
constexpr const auto& kFortranNames = lapack::kNames;
// The C thunks number the same slots from fortran_routines.inc (blasius_lpk_abi.h).
static_assert(kFortranNames.size() == BLF_COUNT_, "generated/fortran_names.hpp and fortran_routines.inc disagree");

/**
 * @brief Slots of a Fortran table: the LAPACK routines, then the BLAS routines the CBLAS Adapter
 *        calls (cblas_adapter/generated/fortran_blas.hpp).
 */
constexpr int kLapackSlots = BLF_COUNT_;
constexpr int kSlots = kLapackSlots + static_cast<int>(cblas_adapter::blas::kNames.size());

/** @brief Index of `base` in the sorted `names`, or -1. */
template <std::size_t N>
int indexIn(const std::array<std::string_view, N>& names, std::string_view base) {
    const auto* it = std::ranges::lower_bound(names, base);
    return (it != names.end() && *it == base) ? static_cast<int>(it - names.begin()) : -1;
}

/** @brief Slot of Fortran routine @p base: its LAPACK slot, or kLapackSlots plus its BLAS position; -1 when neither. */
int fortranSlot(std::string_view base) {
    if (const int lapack = indexIn(kFortranNames, base); lapack >= 0) { return lapack; }
    const int blas = indexIn(cblas_adapter::blas::kNames, base);
    return blas >= 0 ? kLapackSlots + blas : -1;
}

/** @brief The Fortran routine in slot `index` (0 <= index < kSlots). */
std::string_view slotName(int index) {
    return index < kLapackSlots ? kFortranNames[static_cast<std::size_t>(index)]
                                : cblas_adapter::blas::kNames[static_cast<std::size_t>(index - kLapackSlots)];
}

/** @brief Index of @p w in the per-width arrays: 0 for LP64, 1 for ILP64. */
constexpr int widthIndex(IndexWidth w) { return w == IndexWidth::LP64 ? 0 : 1; }
/** @brief "LP64" or "ILP64", for log messages. */
constexpr const char* widthName(IndexWidth w) { return w == IndexWidth::LP64 ? "LP64" : "ILP64"; }

/** @brief Marks a slot nobody has resolved yet (distinct from "absent" = nullptr). */
void* const kUnresolved = reinterpret_cast<void*>(std::uintptr_t{1}); // NOLINT(performance-no-int-to-ptr): a sentinel, never dereferenced

/** @brief What the routine map knows of one LAPACKE routine: its two entry points and the Fortran routines it reaches. */
struct RoutineInfo {
    /** @brief The LP64 and ILP64 builds of the netlib wrapper, in that order. */
    std::array<Entry, 2> entry{};
    /** @brief Fortran routines the wrapper reaches, by base name. */
    std::vector<std::string_view> deps;
    /** @brief The FortranTable slots of deps, in the same order. */
    std::vector<int> slots;
};

/** @brief The routine map, built once on first use (thread-safe static) from both widths' C routine tables. */
const std::unordered_map<std::string_view, RoutineInfo>& routineMap() {
    static const auto map = [] {
        std::unordered_map<std::string_view, RoutineInfo> m;
        const auto add = [&m](const blasius_lpk_routine* rows, std::size_t n, int w) {
            for (std::size_t i = 0; i < n; ++i) {
                auto& info = m[rows[i].name];
                info.entry[w] = rows[i].fn;
                if (w != 0) { continue; }
                std::string_view deps{rows[i].deps};
                while (!deps.empty()) {
                    const auto end = deps.find(' ');
                    const auto dep = deps.substr(0, end);
                    info.deps.push_back(dep);
                    info.slots.push_back(fortranSlot(dep));
                    deps = end == std::string_view::npos ? std::string_view{} : deps.substr(end + 1);
                }
            }
        };
        std::size_t n = 0;
        const auto* r32 = blasius_lpk_routines32(&n);
        add(r32, n, 0);
        const auto* r64 = blasius_lpk_routines64(&n);
        add(r64, n, 1);
        return m;
    }();
    return map;
}

/** @brief The map's entry for @p name, or null when the Adapter does not build it. */
const RoutineInfo* findRoutine(std::string_view name) {
    const auto& m = routineMap();
    const auto it = m.find(name);
    return it == m.end() ? nullptr : &it->second;
}

/** @brief The table bound to this thread, per width (BoundTable). */
thread_local std::array<const FortranTable*, 2> t_bound{};

/** @brief The table bound to this thread at `width`; never null (a missing one aborts). */
const FortranTable& boundTable(IndexWidth width) {
    const FortranTable* table = t_bound[widthIndex(width)];
    if (table == nullptr) {
        // An internal invariant broken, not an event a sink can act on.
        log(LogLevel::Error, {.slot = denseSlot(width == IndexWidth::ILP64)}, "LAPACKE Adapter: ", widthName(width),
            " call with no Fortran table bound; aborting");
        flushLogsBeforeAbort();
        std::abort();
    }
    return *table;
}

/**
 * @brief Fortran routine in slot @p index of the table bound to this thread at @p width.
 *
 * Never null: no bound table, or a slot the provider lacks, is logged and
 * aborts. A thunk cannot report an error, and the Adapter-or-Gap check should
 * have routed such a call elsewhere before it reached the Adapter.
 */
void* boundSymbol(IndexWidth width, int index) {
    const FortranTable* table = &boundTable(width);
    void* fn = table->slot(index);
    if (fn == nullptr) {
        // An internal invariant broken (the route check let it through), not an event a sink can act on.
        log(LogLevel::Error, {.slot = denseSlot(width == IndexWidth::ILP64), .routine = slotName(index)},
            "LAPACKE Adapter: provider has no Fortran routine ", table->mangling().mangle(slotName(index)), " (", widthName(width),
            "); the Adapter-or-Gap check should have routed this call elsewhere; aborting");
        flushLogsBeforeAbort();
        std::abort();
    }
    return fn;
}

/** @brief The NaN-check flag set through the configuration: -1 unset, else 0 or 1. */
std::atomic<int> g_nancheck{-1}; // -1: unset, netlib default applies

/** @brief netlib's default for the NaN check: on unless LAPACKE_NANCHECK is "0"; read once. */
int nancheckDefault() {
    static const int value = [] {
        // netlib LAPACKE's own switch, read through the resolver's environment reader.
        const char* env = config::secure_env("LAPACKE_NANCHECK");
        // NOLINTNEXTLINE(bugprone-unchecked-string-to-number-conversion): atoi, as netlib LAPACKE reads it
        return (env == nullptr || std::atoi(env) != 0) ? 1 : 0;
    }();
    return value;
}

} // namespace

/** @brief The table's slots: kUnresolved until first use, then the provider's address or null, never changed again. */
struct FortranTable::Slots {
    std::array<std::atomic<void*>, kSlots> fn;
    Slots() {
        for (auto& s : fn) {
            s.store(kUnresolved, std::memory_order_relaxed);
        }
    }
};

FortranTable::FortranTable(IndexWidth width, config::FortranMangling mangling, Resolver resolve, config::FortranReturns returns) :
    width_{width}, mangling_{std::move(mangling)}, returns_{returns}, resolve_{std::move(resolve)}, slots_{std::make_unique<Slots>()} {}

FortranTable::~FortranTable() = default;

void* FortranTable::slot(int index) const {
    if (index < 0 || index >= kSlots) { return nullptr; }
    auto& s = slots_->fn[static_cast<std::size_t>(index)];
    void* fn = s.load(std::memory_order_acquire);
    if (fn != kUnresolved) { return fn; }
    const auto symbol = mangling_.mangle(slotName(index));
    void* found = resolve_ ? resolve_(symbol.c_str()) : nullptr;
    // First writer wins; the slot never changes afterwards.
    if (s.compare_exchange_strong(fn, found, std::memory_order_acq_rel)) { return found; }
    return fn;
}

void* FortranTable::routine(std::string_view base) const { return slot(fortranSlot(base)); }

void* FortranTable::blas(int index) const {
    if (index < 0 || index >= kSlots - kLapackSlots) { return nullptr; }
    return slot(kLapackSlots + index);
}

Resolver dlsymResolver(void* handle) {
    return [handle](const char* symbol) { return ::dlsym(handle, symbol); };
}

bool builds(std::string_view lapacke_name) { return findRoutine(lapacke_name) != nullptr; }

std::span<const std::string_view> routines() {
    static const auto names = [] {
        std::vector<std::string_view> v;
        v.reserve(routineMap().size());
        for (const auto& [name, info] : routineMap()) {
            v.push_back(name);
        }
        std::ranges::sort(v);
        return v;
    }();
    return names;
}

std::span<const std::string_view> fortranDeps(std::string_view lapacke_name) {
    const auto* info = findRoutine(lapacke_name);
    return (info != nullptr) ? std::span<const std::string_view>{info->deps} : std::span<const std::string_view>{};
}

bool available(const FortranTable& table, std::string_view lapacke_name) {
    const auto* info = findRoutine(lapacke_name);
    if (info == nullptr) { return false; }
    return std::ranges::all_of(info->slots, [&table](int s) { return table.slot(s) != nullptr; });
}

Entry entry(IndexWidth width, std::string_view lapacke_name) {
    const auto* info = findRoutine(lapacke_name);
    return (info != nullptr) ? info->entry[widthIndex(width)] : nullptr;
}

BoundTable::BoundTable(const FortranTable& table) : width_{table.width()}, previous_{t_bound[widthIndex(table.width())]} {
    t_bound[widthIndex(width_)] = &table;
}

BoundTable::~BoundTable() { t_bound[widthIndex(width_)] = previous_; }

const FortranTable* bindTable(const FortranTable& table) noexcept {
    auto& slot = t_bound[widthIndex(table.width())];
    const FortranTable* previous = slot;
    slot = &table;
    return previous;
}

void restoreTable(IndexWidth width, const FortranTable* previous) noexcept { t_bound[widthIndex(width)] = previous; }

const FortranTable* bound(IndexWidth width) noexcept { return t_bound[widthIndex(width)]; }

bool nancheck() { return blasius_lpk_get_nancheck() != 0; }
void setNancheck(bool on) { g_nancheck.store(on ? 1 : 0, std::memory_order_relaxed); }
void clearNancheck() { g_nancheck.store(-1, std::memory_order_relaxed); }

} // namespace blasius::lapacke_adapter

// --- C half of the Adapter (blasius_lpk_abi.h) ------------------------------

using blasius::lapacke_adapter::IndexWidth;

extern "C" void* blasius_lpk_fsym32(int idx) { return blasius::lapacke_adapter::boundSymbol(IndexWidth::LP64, idx); }

extern "C" void* blasius_lpk_fsym64(int idx) { return blasius::lapacke_adapter::boundSymbol(IndexWidth::ILP64, idx); }

namespace {

/** @brief The C ABI's name for a Fortran return convention. */
blasius_lpk_freturns cReturns(blasius::config::FortranReturns returns) {
    using blasius::config::FortranReturns;
    switch (returns) {
        case FortranReturns::Intel: return BLASIUS_LPK_RETURNS_INTEL;
        case FortranReturns::F2c: return BLASIUS_LPK_RETURNS_F2C;
        case FortranReturns::Gnu: break;
    }
    return BLASIUS_LPK_RETURNS_GNU;
}

} // namespace

extern "C" blasius_lpk_freturns blasius_lpk_freturns32(void) {
    return cReturns(blasius::lapacke_adapter::boundTable(IndexWidth::LP64).returns());
}

extern "C" blasius_lpk_freturns blasius_lpk_freturns64(void) {
    return cReturns(blasius::lapacke_adapter::boundTable(IndexWidth::ILP64).returns());
}

extern "C" void blasius_lpk_xerbla(const char* name, long long info) {
    // netlib's LAPACKE_xerbla cases and wording; other codes stay silent.
    using blasius::LogLevel;
    // The routine is LAPACKE's own name ("LAPACKE_dgesv_work"); the Slot is not known here.
    const blasius::LogFields fields{.event = BLASIUS_LOG_EVENT_XERBLA, .routine = name != nullptr ? name : ""};
    if (info == -1010) { // LAPACK_WORK_MEMORY_ERROR
        blasius::log(LogLevel::Error, fields, "LAPACKE: not enough memory to allocate work array in ", name);
    } else if (info == -1011) { // LAPACK_TRANSPOSE_MEMORY_ERROR
        blasius::log(LogLevel::Error, fields, "LAPACKE: not enough memory to transpose matrix in ", name);
    } else if (info < 0) {
        blasius::log(LogLevel::Error, fields, "LAPACKE: wrong parameter ", -info, " in ", name);
    }
}

extern "C" int blasius_lpk_get_nancheck(void) {
    const int flag = blasius::lapacke_adapter::g_nancheck.load(std::memory_order_relaxed);
    return flag >= 0 ? flag : blasius::lapacke_adapter::nancheckDefault();
}

extern "C" void blasius_lpk_set_nancheck(int flag) { blasius::lapacke_adapter::setNancheck(flag != 0); }
