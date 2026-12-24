// SPDX-License-Identifier: Apache-2.0
/**
 * @file macho_runtime.cpp
 * @brief The LLVM-family OpenMP runtimes of this process on macOS (elf_rebind.hpp declares both
 *        functions; elf_rebind.cpp has the ELF ones).
 */
#include "elf_rebind.hpp"
#include "macho_images.hpp"

#ifdef __APPLE__
#include <cstdlib>
#include <dlfcn.h>
#include <fstream>
#include <new>
#include <string>
#include <unistd.h>

namespace blasius::isolation {

std::vector<LlvmRuntimeObject> mapped_llvm_runtimes() noexcept {
    std::vector<LlvmRuntimeObject> found;
    try {
        for (const auto& loaded : loaded_images()) {
            // The system's own libraries hold no LLVM runtime.
            if (loaded.system()) { continue; }
            // RTLD_NOLOAD keeps the image mapped while it is read; RTLD_FIRST searches it alone.
            // NOLINTNEXTLINE(bugprone-signed-bitwise): dlopen's flags are an int bit set by POSIX
            void* image = dlopen(loaded.path.c_str(), RTLD_LAZY | RTLD_LOCAL | RTLD_NOLOAD | RTLD_FIRST);
            if (image == nullptr) { continue; }
            Dl_info info{};
            const void* fork = dlsym(image, "__kmpc_fork_call");
            if (fork != nullptr && dladdr(fork, &info) != 0) { found.push_back({.path = loaded.path, .base = info.dli_fbase}); }
            dlclose(image);
        }
    } catch (const std::bad_alloc&) { found.clear(); }
    return found;
}

namespace {

/**
 * @brief The registration record a started runtime wrote, or empty.
 * @details macOS has no `/dev/shm`, so libomp writes a file in `/tmp`; a runtime without that code
 *          sets the environment variable of the same name.
 */
std::string registration_record() {
    const std::string key = "__KMP_REGISTERED_LIB_" + std::to_string(getpid());
    // NOLINTNEXTLINE(concurrency-mt-unsafe): a read-only lookup; the runtime writes the record through setenv itself
    if (const char* env = std::getenv(key.c_str()); env != nullptr && *env != 0) { return env; } // BLASIUS_ALLOW_GETENV: not configuration
    std::ifstream file("/tmp/" + key);
    std::string record;
    if (file && std::getline(file, record, '\0')) { return record; }
    return {};
}

} // namespace

std::optional<LlvmRuntimeObject> started_llvm_runtime(const std::vector<LlvmRuntimeObject>& among) noexcept {
    try {
        return runtime_of_record(registration_record(), among);
    } catch (const std::bad_alloc&) { return std::nullopt; }
}

} // namespace blasius::isolation
#endif
