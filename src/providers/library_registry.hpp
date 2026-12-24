// SPDX-License-Identifier: Apache-2.0
/**
 * @file library_registry.hpp
 * @brief Shared library registry: one loaded instance per provider library,
 *        shared by every Surface that selects it.
 *
 * When dense and sparse select the same library (oneMKL through
 * libmkl_rt), both Slots use the same handle: the dense Slot offers the
 * handle it opened (shareLibrary), sparse acquires it from here:
 * one handle, one thread pool. The registry opens a path once and
 * hands the same instance to every later request for that path.
 *
 * The key is the path exactly as configured. Two spellings of one file
 * (`libmkl_rt.so` and `libmkl_rt.so.3`) open twice here, but the OS
 * loader resolves both to the same mapping, so the library itself is
 * still loaded once.
 *
 * Libraries are never closed: a retained symbol table or sparse matrix
 * may still point into one, and DLMgr already keeps mappings alive
 * (RTLD_NODELETE) because provider worker threads outlive dlclose.
 */
#ifndef BLASIUS_PROVIDERS_LIBRARY_REGISTRY_HPP
#define BLASIUS_PROVIDERS_LIBRARY_REGISTRY_HPP
#include <cstddef>
#include <memory>
#include <string>
#include <utility>

#include "dynamic_loader.hpp"

namespace blasius::providers {

/**
 * @brief An opened provider library.
 *
 * Symbol lookup is thread-safe (dlsym); the instance is immutable once the registry hands it out.
 */
class SharedLibrary {
  public:
    /** @brief Never runs while the registry holds the instance, which is for the life of the process. */
    ~SharedLibrary() = default;
    SharedLibrary(const SharedLibrary&) = delete;
    SharedLibrary& operator=(const SharedLibrary&) = delete;
    SharedLibrary(SharedLibrary&&) = delete;
    SharedLibrary& operator=(SharedLibrary&&) = delete;

    /** @brief The library path as it was requested. */
    [[nodiscard]] const std::string& path() const { return path_; }

    /** @brief Entry point `name`, or nullptr when the library lacks it. */
    void* symbol(const char* name) { return loader_.loadFunc(name); }

  private:
    friend class LibraryRegistry;
    /** @brief An unopened library for @p path; only LibraryRegistry creates one. */
    explicit SharedLibrary(std::string path) : path_(std::move(path)) {}

    std::string path_;
    DLMgr loader_;
};

/** @brief A shared reference to a registry instance; the registry keeps one too, so it never drops to zero. */
using LibraryRef = std::shared_ptr<SharedLibrary>;

/**
 * @brief The loaded instance of `path`, opening it on first request. nullptr when it cannot be
 *        opened; `error`, when given, then holds the loader's message.
 *
 * Failures are not cached, so a later request retries.
 */
LibraryRef acquireLibrary(const std::string& path, std::string* error = nullptr);

/**
 * @brief Offer an already-open library to the registry: later requests for `path` share `handle`
 *        instead of opening it again.
 *
 * No effect when the registry already holds `path` (the OS loader hands both opens the same handle)
 * or when `handle` is null. The registry never closes it.
 */
void shareLibrary(const std::string& path, blasius::detail::dl::Handle handle);

/**
 * @brief Test hook: libraries the registry has actually opened so far.
 *
 * Requests that were served by an already-open instance do not count.
 */
std::size_t openedLibraryCount();

} // namespace blasius::providers

#endif // BLASIUS_PROVIDERS_LIBRARY_REGISTRY_HPP
