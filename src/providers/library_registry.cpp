// SPDX-License-Identifier: Apache-2.0
/**
 * @file library_registry.cpp
 * @brief The shared library registry: one handle per configured path, opened
 *        once and never closed.
 *
 * @see library_registry.hpp for why dense and sparse share one handle.
 */
#include "library_registry.hpp"

#include <atomic>
#include <mutex>
#include <unordered_map>

#include "logging.hpp"

namespace blasius::providers {

namespace {

/** @brief Libraries opened so far, for openedLibraryCount(). */
std::atomic<std::size_t> g_opened{0};

/** @brief The registry: every library opened or adopted, by configured path, behind one mutex. */
struct State {
    LogDeferringMutex mtx;
    std::unordered_map<std::string, LibraryRef> libs;
};

/** @brief The process's registry, built on first use. */
State& state() {
    // Leaked on purpose: a stub or a matrix may be used while static
    // destructors run, and the libraries they point into must outlive them.
    static auto* s = new State;
    return *s;
}

} // namespace

/**
 * @brief The only code that creates a SharedLibrary.
 *
 * Befriended by SharedLibrary so its constructor stays private: every instance
 * comes from the registry, so a path is never opened twice here.
 */
class LibraryRegistry {
  public:
    /** @brief The instance for @p path, opening it on first request; null (and @p error set) when the load fails. */
    static LibraryRef open(const std::string& path, std::string* error) {
        auto& s = state();
        std::scoped_lock lk(s.mtx);
        if (auto it = s.libs.find(path); it != s.libs.end()) { return it->second; }

        LibraryRef lib{new SharedLibrary(path)};
        if (lib->loader_.loadLibrary(path.c_str()) == nullptr) {
            if (error != nullptr) { *error = lib->loader_.lastError(); }
            return nullptr;
        }
        g_opened.fetch_add(1, std::memory_order_relaxed);
        s.libs.emplace(path, lib);
        return lib;
    }

    /** @brief Record @p handle as the instance for @p path, unless the registry already holds one. */
    static void adopt(const std::string& path, blasius::detail::dl::Handle handle) {
        auto& s = state();
        std::scoped_lock lk(s.mtx);
        if (s.libs.contains(path)) { return; }
        LibraryRef lib{new SharedLibrary(path)};
        lib->loader_.adopt(handle);
        g_opened.fetch_add(1, std::memory_order_relaxed);
        s.libs.emplace(path, std::move(lib));
    }
};

LibraryRef acquireLibrary(const std::string& path, std::string* error) {
    if (path.empty()) {
        if (error != nullptr) { *error = "empty library path"; }
        return nullptr;
    }
    return LibraryRegistry::open(path, error);
}

void shareLibrary(const std::string& path, blasius::detail::dl::Handle handle) {
    if (path.empty() || handle == nullptr) { return; }
    LibraryRegistry::adopt(path, handle);
}

std::size_t openedLibraryCount() { return g_opened.load(std::memory_order_relaxed); }

} // namespace blasius::providers
