// SPDX-License-Identifier: Apache-2.0
/**
 * @file lapacke_route_none.cpp
 * @brief The LAPACKE route seam (lapacke_route.hpp) in a build without the
 *        LAPACKE Adapter (BLASIUS_FORTRAN_ADAPTERS=OFF): no Fortran table is
 *        ever made, so `auto` behaves as `native` and `adapter` serves no
 *        LAPACKE. The NaN-check flag keeps netlib's default and the set value.
 */
#include <atomic>
#include <cstdlib>

#include "lapacke_route.hpp"
#include "resolver.hpp"

namespace blasius::detail {

namespace {

std::atomic<int> g_nancheck{-1}; // -1: unset, netlib default applies

} // namespace

void FortranTableDeleter::operator()(lapacke_adapter::FortranTable* /*table*/) const noexcept {} // never made

bool adapterBuilt() noexcept { return false; }

FortranTablePtr makeFortranTable(config::IndexWidth /*width*/, const config::FortranMangling& /*mangling*/,
                                 config::FortranReturns /*returns*/, std::function<void*(const char*)> /*lookup*/) {
    return nullptr;
}

bool hasFortranRoutine(const lapacke_adapter::FortranTable& /*table*/, std::string_view /*base*/) { return false; }

bool adapterServes(const lapacke_adapter::FortranTable& /*table*/, DenseRoutine /*routine*/) { return false; }

void* compositeEntry(config::IndexWidth /*width*/, DenseRoutine /*routine*/) { return nullptr; }

void* adapterEntry(config::IndexWidth /*width*/, DenseRoutine /*routine*/) { return nullptr; }

// No Adapter, so no route ends in it and no pinned entry is built
// (BLASIUS_ADAPTER_PIN_SLOTS is ignored).
int adapterPinSlots() noexcept { return 0; }

int adapterPinSlotCapacity() noexcept { return 0; }

PinnedLookup pinnedEntry(const lapacke_adapter::FortranTable& /*table*/, const std::string& /*path*/, DenseRoutine /*routine*/) {
    return {};
}

void releasePinned(const lapacke_adapter::FortranTable& /*table*/) noexcept {}

int adapterPinSlotsUsed(config::IndexWidth /*width*/) noexcept { return 0; }

void setAdapterPinLimit(int /*limit*/) {}

void setAdapterPinCap(int /*cap*/) {}

void setAdapterPinLibsIgnored(bool /*ignored*/) {}

const char* adapterPinTableHash() noexcept { return ""; }

bool adapterNancheck() {
    if (const int flag = g_nancheck.load(std::memory_order_relaxed); flag >= 0) { return flag != 0; }
    static const bool netlib_default = [] {
        const char* env = config::secure_env("LAPACKE_NANCHECK");
        return env == nullptr || std::atoi(env) != 0;
    }();
    return netlib_default;
}

void setAdapterNancheck(bool on) { g_nancheck.store(on ? 1 : 0, std::memory_order_relaxed); }

} // namespace blasius::detail
