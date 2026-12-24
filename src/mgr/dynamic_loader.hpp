// SPDX-License-Identifier: Apache-2.0
/**
 * @file dynamic_loader.hpp
 * @brief DLMgr: one provider library handle, opened and closed through the
 *        platform loader (`dlopen` or `LoadLibrary`).
 *
 * Runtime load (GLOSSARY.md, "Binding mode") is BLASius opening a provider
 * itself. DLMgr wraps the loader calls behind one interface
 * (dl.hpp spells them per platform) and owns the handle: it
 * closes it on destruction and logs, rather than throws, when that fails.
 */
#ifndef BLASIUS_MGR_DYNAMIC_LOADER_HPP
#define BLASIUS_MGR_DYNAMIC_LOADER_HPP
#include "dl.hpp"
#include "logging.hpp"

/**
 * @brief Owns one dynamic library handle: open, look up symbols, close.
 *
 * Not thread-safe by itself: the dispatch table opens and closes providers
 * under its Slot locks.
 */
class DLMgr {
  private:
    blasius::detail::dl::Handle lib_handle_{nullptr}; /**< The held handle; null when none. */

  public:
    DLMgr() = default;

    DLMgr(const DLMgr&) = delete;
    DLMgr(DLMgr&&) = delete;
    DLMgr& operator=(DLMgr&&) = delete;
    DLMgr& operator=(const DLMgr&) = delete;

    /**
     * @brief Open a library and hold its handle.
     * @tparam T The name's type; only `const char*` is defined.
     * @param lib_name A path, or a name for the loader's search.
     * @return The handle, or null when the loader failed (see lastError()).
     */
    template <class T>
    blasius::detail::dl::Handle loadLibrary(T lib_name);

    /**
     * @brief Close the held library handle.
     *
     * Returns true on success (dl::close normalises dlclose and FreeLibrary).
     */
    bool closeLibrary() {
        const bool ok = blasius::detail::dl::close(lib_handle_);
        lib_handle_ = nullptr;
        return ok;
    }
    /**
     * @brief Look up a symbol in the held library only.
     * @param f_name The exact symbol name (already mangled).
     * @return Its address, or null when absent or when no library is held.
     */
    void* loadFunc(const char* f_name) {
        // dlsym(nullptr, ...) is RTLD_DEFAULT on glibc; never fall through to a
        // global-scope lookup when no library is held.
        if (lib_handle_ == nullptr) { return nullptr; }
        return blasius::detail::dl::sym(lib_handle_, f_name);
    }

    /**
     * @brief Hold a handle opened elsewhere (provider isolation opens with its own flags).
     *
     * Any handle already held is closed first.
     */
    void adopt(blasius::detail::dl::Handle handle) {
        if (lib_handle_ != nullptr) { closeLibrary(); }
        lib_handle_ = handle;
    }

    /** @brief The held handle, or null. */
    [[nodiscard]] blasius::detail::dl::Handle handle() const { return lib_handle_; }

    /** @brief Whether a library handle is currently held. */
    [[nodiscard]] bool isLoaded() const { return lib_handle_ != nullptr; }

    /** @brief Human-readable description of the most recent loader error. */
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static): callers ask the loader that failed
    [[nodiscard]] const char* lastError() const {
        const char* msg = blasius::detail::dl::last_error();
        return (msg != nullptr) ? msg : "unknown dynamic-loader error";
    }

    /** @brief Close the held library; a failure is logged as a Warning. */
    virtual ~DLMgr() {
        // A destructor has no caller to tell; the record says what the loader said.
        if ((lib_handle_ != nullptr) && (!closeLibrary())) {
            blasius::log(blasius::LogLevel::Warning, {}, "could not close a provider library: ", lastError());
        }
    };
};

/**
 * @brief Specialisation defined in dynamic_loader.cpp; declared here so other translation units can
 *        link against it.
 */
template <>
blasius::detail::dl::Handle DLMgr::loadLibrary(const char* lib_name);

#endif // BLASIUS_MGR_DYNAMIC_LOADER_HPP
