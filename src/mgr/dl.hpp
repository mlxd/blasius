// SPDX-License-Identifier: Apache-2.0
/**
 * @file dl.hpp
 * @brief blasius::detail::dl: the platform's dynamic loader behind one set of inline functions.
 *
 * DLMgr (dynamic_loader.hpp) and the provider code open, search and close libraries through these
 * functions instead of calling `dlopen` or `LoadLibraryExA` themselves, so the platform test sits
 * here once rather than at every call site.
 *
 * Windows (`_WIN32`) uses the Win32 loader API; that branch is kept but not built or tested today
 * Every other platform (Linux, macOS, the BSDs) uses POSIX `<dlfcn.h>`.
 *
 * The contract is the same on both:
 * - `open` returns a null Handle on failure, and last_error() then says why.
 * - `sym` returns the symbol's address as `void*`, or null when it is absent.
 * - `close` returns true on success (`dlclose` returns 0 on success, `FreeLibrary` non-zero).
 * - `loaded_path` names the file the loader actually opened, where the platform can tell.
 */
#ifndef BLASIUS_MGR_DL_HPP
#define BLASIUS_MGR_DL_HPP

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX // keep <windows.h> from defining min/max macros
#endif
#include <cstdio>
#include <windows.h>

namespace blasius::detail::dl {

/** @brief HMODULE: the base address of the loaded module. */
using Handle = HMODULE;

/** @brief Open the library at @p path with the default search; null on failure. */
inline Handle open(const char* path) noexcept { return LoadLibraryExA(path, nullptr, 0); }

/** @brief The address of @p name in @p h, or null when absent. */
inline void* sym(Handle h, const char* name) noexcept {
    // GetProcAddress returns FARPROC; callers cast to the routine's own pointer type.
    return reinterpret_cast<void*>(GetProcAddress(h, name));
}

/** @brief Release @p h; true on success. */
inline bool close(Handle h) noexcept { return FreeLibrary(h) != 0; }

/**
 * @brief Text for the calling thread's last Win32 error code, or nullptr when the code is zero.
 *
 * The returned buffer is thread-local and is overwritten by the next call on the same thread.
 */
inline const char* last_error() noexcept {
    const DWORD code = GetLastError();
    if (code == 0) { return nullptr; }

    thread_local char buf[512];
    const DWORD len = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, buf,
                                     static_cast<DWORD>(sizeof(buf)), nullptr);
    if (len == 0) {
        std::snprintf(buf, sizeof(buf), "Win32 error %lu", static_cast<unsigned long>(code));
        return buf;
    }
    // System messages end with a line break; drop it (and any trailing space).
    DWORD end = len;
    while (end > 0 && (buf[end - 1] == '\r' || buf[end - 1] == '\n' || buf[end - 1] == ' ')) {
        --end;
    }
    buf[end] = '\0';
    return buf;
}

/** @brief Not looked up on Windows: always null. */
inline const char* loaded_path(Handle /*h*/) noexcept { return nullptr; }

} // namespace blasius::detail::dl

#else // POSIX

#include <dlfcn.h>
#ifdef __linux__
#include <link.h>
#endif

namespace blasius::detail::dl {

/** @brief The opaque handle `dlopen` returns. */
using Handle = void*;

/** @brief `dlopen(path, mode)`: @p mode is the `RTLD_*` bits; null on failure. */
inline Handle open(const char* path, int mode) noexcept { return ::dlopen(path, mode); }

/** @brief `dlsym`: the address of @p name in @p h, or null when absent. */
inline void* sym(Handle h, const char* name) noexcept { return ::dlsym(h, name); }

/** @brief `dlclose`; true on success. */
inline bool close(Handle h) noexcept { return ::dlclose(h) == 0; }

/** @brief `dlerror`: the most recent loader error, or nullptr when none since the last call. */
inline const char* last_error() noexcept {
    return ::dlerror(); // NOLINT(concurrency-mt-unsafe): glibc and macOS keep the dlerror state per thread
}

/**
 * @brief The file the loader opened for @p h (its link-map name), or nullptr when unknown.
 *
 * Linux only: a leaf name such as `libopenblas.so.0` becomes the path the search found. Null for
 * a null handle, an empty name (the main program) and on other platforms.
 */
inline const char* loaded_path([[maybe_unused]] Handle h) noexcept {
#ifdef __linux__
    link_map* lm = nullptr;
    if (h == nullptr || ::dlinfo(h, RTLD_DI_LINKMAP, static_cast<void*>(&lm)) != 0 || lm == nullptr || lm->l_name == nullptr ||
        *lm->l_name == '\0') {
        return nullptr;
    }
    return lm->l_name;
#else
    return nullptr;
#endif
}

} // namespace blasius::detail::dl

#endif

namespace blasius::detail::dl {

/** @brief last_error(), or a stand-in text when the loader left none: never null. */
inline const char* error_text() noexcept {
    const char* message = last_error();
    return message != nullptr ? message : "unknown dynamic-loader error";
}

} // namespace blasius::detail::dl

#endif // BLASIUS_MGR_DL_HPP
