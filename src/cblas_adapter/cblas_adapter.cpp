// SPDX-License-Identifier: Apache-2.0
/**
 * @file cblas_adapter.cpp
 * @brief CBLAS Adapter runtime: the routine map, the per-thread table lookup the
 *        generated wrappers call, and the Gap check.
 *
 * The wrappers themselves are generated (generated/cblas_wrappers.inc, from
 * tools/gen_cblas_adapter.py). What they need at run time lives here: the
 * FortranTable bound to the calling thread (shared with the LAPACKE Adapter,
 * which owns BoundTable), the xerbla-style error report for a bad enum
 * argument, and a map from each `cblas_*` name to its wrapper and the Fortran
 * BLAS routines it reaches. available() answers from that map, so a routine
 * whose Fortran routines the provider lacks is a Gap, never a call that
 * reaches a null pointer.
 *
 * @see cblas_adapter.hpp for the module's contract; ADR 0012 for the Fortran
 *      return convention.
 */
#include "cblas_adapter.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "cblas_adapter_support.hpp"
#include "logging.hpp"

namespace blasius::cblas_adapter {
namespace detail {
namespace {

/** @brief "LP64" or "ILP64", for log messages. */
constexpr const char* widthName(IndexWidth w) { return w == IndexWidth::LP64 ? "LP64" : "ILP64"; }

/** @brief The table bound to this thread at `width`; never null (a missing one aborts). */
const FortranTable& boundTable(IndexWidth width) {
    const FortranTable* table = lapacke_adapter::bound(width);
    if (table == nullptr) {
        // An internal invariant broken, not an event a sink can act on.
        log(LogLevel::Error, {.slot = denseSlot(width == IndexWidth::ILP64)}, "CBLAS Adapter: ", widthName(width),
            " call with no Fortran table bound; aborting");
        flushLogsBeforeAbort();
        std::abort();
    }
    return *table;
}

// The wrappers and their table (tools/gen_cblas_adapter.py).
#include "generated/cblas_wrappers.inc"

} // namespace

void* boundBlas(IndexWidth width, int index) {
    const FortranTable& table = boundTable(width);
    void* fn = table.blas(index);
    if (fn == nullptr) {
        const auto name = blas::kNames.at(static_cast<std::size_t>(index));
        // An internal invariant broken (the route check let it through), not an event a sink can act on.
        log(LogLevel::Error, {.slot = denseSlot(width == IndexWidth::ILP64), .routine = name},
            "CBLAS Adapter: provider has no Fortran routine ", table.mangling().mangle(name), " (", widthName(width),
            "); the Adapter-or-Gap check should have routed this call elsewhere; aborting");
        flushLogsBeforeAbort();
        std::abort();
    }
    return fn;
}

Returns boundReturns(IndexWidth width) { return boundTable(width).returns(); }

void reportBadArg(IndexWidth width, std::string_view routine, int argno, int value) {
    // netlib's cblas_xerbla wording; the call then returns, as netlib's does after reporting.
    log(LogLevel::Error, {.event = BLASIUS_LOG_EVENT_XERBLA, .slot = denseSlot(width == IndexWidth::ILP64), .routine = routine},
        "CBLAS: parameter ", argno, " to routine ", routine, " was incorrect (value ", value, ")");
}

void reportNoMemory(IndexWidth width, std::string_view routine) {
    log(LogLevel::Error, {.event = BLASIUS_LOG_EVENT_XERBLA, .slot = denseSlot(width == IndexWidth::ILP64), .routine = routine},
        "CBLAS: not enough memory for the row-major conjugated copy in ", routine, "; the call does nothing");
}

} // namespace detail

namespace {

/** @brief What the routine map knows of one CBLAS routine: its two entry points and the Fortran routines it calls. */
struct RoutineInfo {
    /** @brief The LP64 and ILP64 wrappers, in that order. */
    std::array<Entry, 2> entry{};
    /** @brief Fortran BLAS routines the wrapper calls, by base name. */
    std::vector<std::string_view> deps;
    std::vector<int> slots; /**< blas::kNames positions of deps */
};

/** @brief Position of Fortran routine @p base in blas::kNames (sorted, so a binary search), or -1. */
int blasSlot(std::string_view base) {
    const auto* it = std::ranges::lower_bound(blas::kNames, base);
    return (it != blas::kNames.end() && *it == base) ? static_cast<int>(it - blas::kNames.begin()) : -1;
}

/** @brief The routine map, built once from the generated table on first use (thread-safe static). */
const std::unordered_map<std::string_view, RoutineInfo>& routineMap() {
    static const auto map = [] {
        std::unordered_map<std::string_view, RoutineInfo> m;
        for (const auto& row : detail::routineRows()) {
            auto& info = m[row.name];
            info.entry = {row.lp64, row.ilp64};
            std::string_view deps{row.deps};
            while (!deps.empty()) {
                const auto end = deps.find(' ');
                const auto dep = deps.substr(0, end);
                info.deps.push_back(dep);
                info.slots.push_back(blasSlot(dep));
                deps = end == std::string_view::npos ? std::string_view{} : deps.substr(end + 1);
            }
        }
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

} // namespace

bool builds(std::string_view cblas_name) { return findRoutine(cblas_name) != nullptr; }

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

std::span<const std::string_view> fortranDeps(std::string_view cblas_name) {
    const auto* info = findRoutine(cblas_name);
    return (info != nullptr) ? std::span<const std::string_view>{info->deps} : std::span<const std::string_view>{};
}

bool available(const FortranTable& table, std::string_view cblas_name) {
    const auto* info = findRoutine(cblas_name);
    if (info == nullptr) { return false; }
    return std::ranges::all_of(info->slots, [&table](int s) { return table.blas(s) != nullptr; });
}

Entry entry(IndexWidth width, std::string_view cblas_name) {
    const auto* info = findRoutine(cblas_name);
    return (info != nullptr) ? info->entry[width == IndexWidth::LP64 ? 0 : 1] : nullptr;
}

} // namespace blasius::cblas_adapter
