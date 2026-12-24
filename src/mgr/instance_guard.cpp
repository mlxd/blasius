// SPDX-License-Identifier: Apache-2.0
/**
 * @file instance_guard.cpp
 * @brief Duplicate-instance guard.
 *
 * Two copies of libblasius in one process each hold their own dispatch
 * table, so a Swap or configuration change made through one never
 * reaches the other. At load, each instance looks for the environment
 * variable __BLASIUS_INSTANCE_<pid>. If it is absent this instance
 * claims it (value: "<load address> <path>"); if it names a different
 * instance, one Warning is logged naming both paths.
 *
 * The variable is keyed by pid, so a child created by fork+exec (a new
 * pid) inherits the variable without matching it and stays silent. A
 * bare exec keeps the pid and the variable, so a record only counts when
 * the path it names is mapped in this process and is not this instance;
 * anything else is stale and is overwritten without a message.
 * Warn-only: there is no abort option.
 *
 * In a static build this translation unit is an archive member and runs
 * only when something else pulls it in; the guard is a shared-library
 * feature.
 */
#include <cstdio>
#include <cstdlib>
#include <string>

#include "logging.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace {

/** @brief This copy of libblasius: its path and its address, for the duplicate check. */
struct Self {
    std::string address;
    std::string path;
};

/** @brief Describe the copy of libblasius this code is in. */
Self describeSelf() {
    Self self;
    char addr[32];
#ifdef _WIN32
    HMODULE module = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(&describeSelf), &module)) {
        char buf[MAX_PATH];
        const DWORD n = GetModuleFileNameA(module, buf, MAX_PATH);
        if (n > 0 && n < MAX_PATH) { self.path.assign(buf, n); }
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): %p is the instance marker's recorded address format
    std::snprintf(addr, sizeof(addr), "%p", static_cast<void*>(module));
#else
    Dl_info info{};
    void* base = nullptr;
    if (dladdr(reinterpret_cast<void*>(&describeSelf), &info) != 0) {
        base = info.dli_fbase;
        if (info.dli_fname != nullptr) { self.path = info.dli_fname; }
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): %p is the instance marker's recorded address format
    std::snprintf(addr, sizeof(addr), "%p", base);
#endif
    if (self.path.empty()) { self.path = "<unknown>"; }
    self.address = addr;
    return self;
}

std::string envName() {
#ifdef _WIN32
    const unsigned long pid = GetCurrentProcessId();
#else
    const auto pid = static_cast<unsigned long>(getpid());
#endif
    return "__BLASIUS_INSTANCE_" + std::to_string(pid);
}

/** @brief Set an environment variable (the marker one copy leaves for the next). */
void setEnv(const std::string& name, const std::string& value) {
#ifdef _WIN32
    _putenv_s(name.c_str(), value.c_str());
#else
    // NOLINTNEXTLINE(concurrency-mt-unsafe): the instance marker, read and written once at load (see the file comment)
    setenv(name.c_str(), value.c_str(), 1);
#endif
}

/**
 * @brief True when `path` is a libblasius mapped into this process that is not this instance.
 *
 * A record left by an earlier process image (exec keeps both the pid and the environment) names a
 * path that is either unmapped or is this very instance, so it is never reported.
 */
bool otherInstanceMapped(const std::string& path, const std::string& selfAddress) {
    char addr[32];
#ifdef _WIN32
    const HMODULE module = GetModuleHandleA(path.c_str());
    if (!module) { return false; }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): %p is the instance marker's recorded address format
    std::snprintf(addr, sizeof(addr), "%p", static_cast<void*>(module));
    return selfAddress != addr;
#else
    void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_NOLOAD);
    if (handle == nullptr) { return false; }
    bool other = false;
    // The mapped instance's own load address, whichever name it was reached by.
    if (void* sym = dlsym(handle, "blasius_version")) {
        Dl_info info{};
        if (dladdr(sym, &info) != 0) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): %p is the instance marker's recorded address format
            std::snprintf(addr, sizeof(addr), "%p", info.dli_fbase);
            other = selfAddress != addr;
        }
    }
    dlclose(handle);
    return other;
#endif
}

/** @brief Clear an environment variable. */
void clearEnv(const std::string& name) {
#ifdef _WIN32
    _putenv_s(name.c_str(), "");
#else
    unsetenv(name.c_str()); // NOLINT(concurrency-mt-unsafe): the instance marker, read and written once at load (see the file comment)
#endif
}

/** @brief Load-time check: claim the process's instance marker, or log that another copy of libblasius already holds it. */
[[gnu::constructor]] void claimInstance() {
    const std::string name = envName();
    const Self self = describeSelf();
    // NOLINTNEXTLINE(concurrency-mt-unsafe): the instance marker, read and written once at load (see the file comment)
    const char* existing = std::getenv(name.c_str()); // BLASIUS_ALLOW_GETENV: in-process instance marker, not configuration
    if ((existing == nullptr) || ((*existing) == 0)) {
        setEnv(name, self.address + " " + self.path);
        return;
    }
    const std::string other{existing};
    const auto split = other.find(' ');
    const std::string otherAddress = other.substr(0, split);
    const std::string otherPath = split == std::string::npos ? "<unknown>" : other.substr(split + 1);
    if (otherAddress == self.address || !otherInstanceMapped(otherPath, self.address)) {
        setEnv(name, self.address + " " + self.path); // stale or our own: take over silently
        return;
    }
    blasius::log(blasius::LogLevel::Warning, {.event = BLASIUS_LOG_EVENT_DUPLICATE_INSTANCE},
                 "libblasius is loaded twice in this process: ", self.path, " and ", otherPath,
                 ". Each instance has its own dispatch table: Swap and configuration in one instance "
                 "do not reach the other.");
}

/**
 * @brief Release the claim when the claiming instance unloads, so a later load from another path is
 *        not reported as a duplicate of something that is gone.
 */
[[gnu::destructor]] void releaseInstance() {
    const std::string name = envName();
    // NOLINTNEXTLINE(concurrency-mt-unsafe): the instance marker, read and written once at load (see the file comment)
    const char* existing = std::getenv(name.c_str()); // BLASIUS_ALLOW_GETENV: in-process instance marker, not configuration
    if (existing == nullptr) { return; }
    const Self self = describeSelf();
    if (std::string{existing}.starts_with(self.address + " ")) { clearEnv(name); }
}

} // namespace
