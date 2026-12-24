// SPDX-License-Identifier: Apache-2.0
/**
 * @file status.cpp
 * @brief blasius_status_string, the caller attribution shared by the C layer, and the discovery
 *        directory the Python package hands in.
 */
#include <optional>
#include <string>
#include <string_view>

#include "blasius/blasius_status.h"
#include "blasius_private.h"
#include "c_enum.hpp"
#include "capi_support.hpp"
#include "discovery.hpp"

namespace blasius::capi {

namespace {

/** @brief The attribution blasius_private_attribute_next left for this thread's next request. */
struct PendingAttribution {
    bool set = false;
    std::string module;
    std::string file;
};

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): per-thread state by design
thread_local PendingAttribution t_pending;

} // namespace

/** @brief The caller of a C entry point, from its return address (`dladdr`). */
config::caller_info requestCaller(const void* return_address) {
    if (t_pending.set) {
        t_pending.set = false;
        return config::caller_info{.object = std::move(t_pending.module), .file = std::move(t_pending.file)};
    }
    return config::caller_from_address(return_address);
}

} // namespace blasius::capi

extern "C" {

const char* blasius_status_string(blasius_status status) {
    switch (blasius::c_value(status)) { // the caller's int, never an out-of-range enum
        case BLASIUS_STATUS_OK: return "ok";
        case BLASIUS_STATUS_INCOMPLETE_IDENTITY: return "incomplete_identity";
        case BLASIUS_STATUS_UNKNOWN_KEY: return "unknown_key";
        case BLASIUS_STATUS_BAD_VALUE: return "bad_value";
        case BLASIUS_STATUS_BUFFER_TOO_SMALL: return "buffer_too_small";
        case BLASIUS_STATUS_SHADOWED: return "shadowed";
        case BLASIUS_STATUS_ALREADY_RESOLVED: return "already_resolved";
        case BLASIUS_STATUS_SWAPPED_WITH_BYPASS: return "swapped_with_bypass";
        case BLASIUS_STATUS_LIBRARY_NOT_FOUND: return "library_not_found";
        case BLASIUS_STATUS_SYMBOL_NOT_FOUND: return "symbol_not_found";
        case BLASIUS_STATUS_NO_PROVIDER: return "no_provider";
        case BLASIUS_STATUS_UNSUPPORTED: return "unsupported";
        case BLASIUS_STATUS_PROVIDER_FAILURE: return "provider_failure";
        case BLASIUS_STATUS_ISOLATION_FAILED: return "isolation_failed";
        case BLASIUS_STATUS_REFUSED_SAME_NAMES_BOTH_WIDTHS: return "refused_same_names_both_widths";
        case BLASIUS_STATUS_REFUSED_OPENMP_FAMILY: return "refused_openmp_family";
        case BLASIUS_STATUS_INTERNAL_ERROR: return "internal_error";
        case BLASIUS_STATUS_UNSERVED: return "unserved";
        default: return "unknown";
    }
}

void blasius_private_attribute_next(const char* module, const char* file) {
    auto& p = blasius::capi::t_pending;
    try {
        if (module == nullptr && file == nullptr) {
            p = {};
            return;
        }
        p.module = module != nullptr ? module : "";
        p.file = file != nullptr ? file : "";
        p.set = true;
    } catch (...) { // out of memory: no attribution rather than a wrong one
        p.set = false;
    }
}

blasius_status blasius_private_set_discovery_dir(const char* word, blasius_width width, const char* dir) {
    return blasius::capi::guarded([&]() -> blasius_status {
        const int wv = blasius::c_value(width); // the caller's int, never an out-of-range enum
        if (word == nullptr || (wv != BLASIUS_WIDTH_LP64 && wv != BLASIUS_WIDTH_ILP64)) { return BLASIUS_STATUS_BAD_VALUE; }
        const auto w = wv == BLASIUS_WIDTH_ILP64 ? blasius::config::IndexWidth::ILP64 : blasius::config::IndexWidth::LP64;
        const auto d = dir != nullptr ? std::optional<std::string_view>{dir} : std::nullopt;
        return blasius::capi::toC(blasius::providers::setBindingDir(word, w, d));
    });
}

} // extern "C"
