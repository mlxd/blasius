// SPDX-License-Identifier: Apache-2.0
/**
 * @file dynamic_loader.cpp
 * @brief DLMgr::loadLibrary for a C string: open a provider library with the
 *        platform loader (dynamic_loader.hpp).
 */
#include "dynamic_loader.hpp"

template <>
blasius::detail::dl::Handle DLMgr::loadLibrary(const char* lib_name) {
#ifndef _WIN32
    // RTLD_NODELETE keeps the library mapped when the handle is closed.
    //
    // Closing it for real is not safe here: BLAS providers start worker
    // threads (OpenMP runtimes in particular), and those threads outlive
    // dlclose. Since the process-wide DispatchTable is a static, its handles
    // are released during static destruction — with the provider's threads
    // still alive — which segfaults inside the threading runtime. The same
    // hazard applies mid-run whenever a slot's provider is replaced.
    //
    // Keeping the mapping costs address space only: closeLibrary() still drops
    // the handle, so a subsequent load re-resolves symbols normally.
#ifdef RTLD_NODELETE
    constexpr int keep_mapped = RTLD_NODELETE;
#else
    constexpr int keep_mapped = 0;
#endif
    lib_handle_ = blasius::detail::dl::open(lib_name, RTLD_LAZY | RTLD_LOCAL | keep_mapped);
#else
    lib_handle_ = blasius::detail::dl::open(lib_name);
#endif
    return lib_handle_;
}
