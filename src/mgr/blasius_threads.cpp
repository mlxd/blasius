// SPDX-License-Identifier: Apache-2.0
/**
 * @file blasius_threads.cpp
 * @brief Public C endpoints for implementation-agnostic thread control.
 *
 * One pair of functions that works whatever provider is loaded: BLASius keeps one requested count
 * and delivers it on every calling thread (thread_control.hpp). The setters per provider family are
 * chosen at the provider's first prepare from the preset's `thread_control` fact; a count requested
 * before any provider is loaded is recorded and applied as each is prepared.
 */
#include "blasius/blasius.h"
#include "capi_support.hpp"
#include "dispatch_table.hpp"
#include "sparse_slots.hpp"

extern "C" {

/**
 * @brief An Application override of `threads`: recorded for providers prepared later and applied
 *        to every loaded provider (both index widths) now; each thread re-applies it on its next
 *        call.
 */
BLASIUS_API blasius_status blasius_set_num_threads(int num_threads) {
    return blasius::capi::guarded([&]() -> blasius_status {
        if (num_threads < 0) { return BLASIUS_STATUS_BAD_VALUE; }
        auto& table = blasius::DispatchTable::instance();
        const auto applied = table.setNumThreads(num_threads);
        // One count covers every Slot: the sparse ones too.
        if (const auto count = table.requestedThreads()) { blasius::sparse::SparseSlots::instance().applyNumThreads(*count); }
        // Providers are Active and none can be controlled; the count is recorded.
        if (!applied && applied.error() == blasius::Status::SymbolNotFound) { return BLASIUS_STATUS_UNSUPPORTED; }
        return blasius::capi::toC(blasius::toStatus(applied));
    });
}

/**
 * @brief BLASius's requested count: 0 when none has been requested, the resolved count for a
 *        request of 0. It never asks a provider and never loads one.
 */
BLASIUS_API int blasius_get_num_threads(void) {
    try {
        return blasius::DispatchTable::instance().getNumThreads();
    } catch (...) { return 0; } // nothing crosses the ABI
}

/**
 * @brief The requested count, else the Active provider's own, else the physical cores; at least 1.
 */
BLASIUS_API int blasius_get_effective_num_threads(void) {
    try {
        return blasius::DispatchTable::instance().effectiveNumThreads();
    } catch (...) { return 1; } // nothing crosses the ABI
}

} // extern "C"
