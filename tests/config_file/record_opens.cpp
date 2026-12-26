// SPDX-License-Identifier: Apache-2.0
/**
 * @file record_opens.cpp
 * @brief Preloaded, it writes the path of every file a program opens or looks for to standard error.
 *
 * Stands in for strace, which a machine may not have. It sees the calls that go through the C
 * library's functions below; the test that uses it first checks that it sees the configuration file
 * being read.
 */
#include <cstdarg>
#include <cstdio>
#include <dlfcn.h>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace {

/** @brief Write `path` down, and return the C library's own function called `name`. */
template <typename Function>
Function* recorded(const char* path, const char* name) {
    const std::string line = "open: " + std::string{path != nullptr ? path : "(null)"} + "\n";
    static_cast<void>(std::fputs(line.c_str(), stderr));
    return reinterpret_cast<Function*>(dlsym(RTLD_NEXT, name));
}

/** @brief Whether a call with these flags passes a mode, as open(2) says. */
constexpr bool takesMode(int flags) { return (flags & O_CREAT) != 0 || (flags & O_TMPFILE) == O_TMPFILE; }

} // namespace

extern "C" {

int open(const char* path, int flags, ...) {
    std::va_list rest;
    va_start(rest, flags);
    const mode_t mode = takesMode(flags) ? va_arg(rest, mode_t) : 0;
    va_end(rest);
    return recorded<int(const char*, int, ...)>(path, "open")(path, flags, mode);
}

int open64(const char* path, int flags, ...) {
    std::va_list rest;
    va_start(rest, flags);
    const mode_t mode = takesMode(flags) ? va_arg(rest, mode_t) : 0;
    va_end(rest);
    return recorded<int(const char*, int, ...)>(path, "open64")(path, flags, mode);
}

int openat(int directory, const char* path, int flags, ...) {
    std::va_list rest;
    va_start(rest, flags);
    const mode_t mode = takesMode(flags) ? va_arg(rest, mode_t) : 0;
    va_end(rest);
    return recorded<int(int, const char*, int, ...)>(path, "openat")(directory, path, flags, mode);
}

std::FILE* fopen(const char* path, const char* mode) { return recorded<std::FILE*(const char*, const char*)>(path, "fopen")(path, mode); }

std::FILE* fopen64(const char* path, const char* mode) {
    return recorded<std::FILE*(const char*, const char*)>(path, "fopen64")(path, mode);
}

int access(const char* path, int how) noexcept { return recorded<int(const char*, int)>(path, "access")(path, how); }

int stat(const char* path, struct stat* out) noexcept { return recorded<int(const char*, struct stat*)>(path, "stat")(path, out); }

} // extern "C"
