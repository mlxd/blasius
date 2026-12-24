// SPDX-License-Identifier: Apache-2.0
/**
 * @file command.cpp
 * @brief What the subcommands of `blasius` share (see command.hpp).
 */
#include "command.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#include "blasius/blasius.h"
#include "build_config.hpp"

// The process environment, for building each worker's. POSIX declares it only in programs.
extern "C" char** environ; // NOLINT(readability-redundant-declaration): unistd.h declares it only under _GNU_SOURCE

namespace fs = std::filesystem;

namespace blasius::command {
namespace {

/** @brief This executable's path, for starting workers. */
std::string self_path() {
#ifdef __APPLE__
    std::uint32_t size = 0;
    (void)_NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) { return {}; }
    path.resize(std::strlen(path.c_str()));
    return path;
#else
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec).string();
#endif
}

/** @brief The null-terminated pointer array posix_spawn takes, over `strings`. */
std::vector<char*> pointers(std::vector<std::string>& strings) {
    std::vector<char*> out;
    out.reserve(strings.size() + 1);
    for (auto& s : strings) {
        out.push_back(s.data());
    }
    out.push_back(nullptr);
    return out;
}

} // namespace

std::string library_path() {
    Dl_info info{};
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): dladdr takes any address in the object
    if (dladdr(reinterpret_cast<const void*>(&blasius_version), &info) == 0 || info.dli_fname == nullptr) { return {}; }
    const fs::path p(info.dli_fname);
    return p.is_absolute() ? p.lexically_normal().string() : std::string{};
}

std::string default_config_file() {
    if (build::kConfigDir) { return std::string{*build::kConfigDir} + "/blasius.toml"; }
    const std::string library = library_path();
    if (library.empty()) { return {}; }
    return (fs::path(library).parent_path() / ".." / "etc" / "blasius" / "blasius.toml").lexically_normal().string();
}

std::vector<std::string> environment() {
    std::vector<std::string> out;
    for (char** e = environ; e != nullptr && *e != nullptr; ++e) {
        out.emplace_back(*e);
    }
    return out;
}

std::optional<std::string> config_variable() {
    // Only shown to the user: configuration itself is read by the resolver (no getenv in src/).
    constexpr std::string_view name = "BLASIUS_CONFIG=";
    for (const auto& kv : environment()) {
        if (kv.starts_with(name)) { return kv.substr(name.size()); }
    }
    return std::nullopt;
}

std::vector<std::string> environment_for(std::string_view slot, std::string_view provider) {
    std::vector<std::string> env = environment();
    std::erase_if(env, [](const std::string& kv) { return kv.starts_with("BLASIUS_"); });
    std::string name = "BLASIUS_";
    for (const char c : slot) {
        name += c == '.' ? '_' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    env.emplace_back("BLASIUS_CONFIG=");
    env.push_back(name + "_PROVIDER=" + std::string(provider));
    return env;
}

worker_end run_worker_process(const invocation& call, const std::vector<std::string>& args, std::vector<std::string> env, double seconds,
                              const std::function<void(std::string_view)>& on_line) {
    std::vector<std::string> command = {self_path()};
    if (command.front().empty()) { return {.failure = "cannot find this executable to start a worker"}; }
    for (const auto& d : call.discovery) {
        command.insert(command.end(), {"--discovery-dir", d});
    }
    command.insert(command.end(), args.begin(), args.end());
    const std::vector<char*> argv = pointers(command);
    const std::vector<char*> envp = pointers(env);

    std::array<int, 2> fds{};
    if (pipe(fds.data()) != 0) { return {.failure = "pipe: " + std::generic_category().message(errno)}; }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addclose(&actions, fds[0]);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, fds[1]);
    pid_t pid = 0;
    const int rc = posix_spawn(&pid, argv.front(), &actions, nullptr, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    close(fds[1]);
    if (rc != 0) {
        close(fds[0]);
        return {.failure = "cannot start a worker: " + std::generic_category().message(rc)};
    }

    // Read its lines as they come, so what it said before a crash or the time limit still counts.
    const auto limit = std::chrono::steady_clock::now() +
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
    std::string pending;
    worker_end end;
    std::array<char, 4096> chunk{};
    for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(limit - std::chrono::steady_clock::now()).count();
        if (left <= 0) {
            end.timed_out = true;
            break;
        }
        pollfd p{.fd = fds[0], .events = POLLIN, .revents = 0};
        const int ready = poll(&p, 1, static_cast<int>(std::min<long long>(left, 1000)));
        if (ready < 0 && errno == EINTR) { continue; }
        if (ready == 0) { continue; }
        const ssize_t got = read(fds[0], chunk.data(), chunk.size());
        if (got < 0 && errno == EINTR) { continue; }
        if (got <= 0) { break; }
        pending.append(chunk.data(), static_cast<std::size_t>(got));
        for (auto nl = pending.find('\n'); nl != std::string::npos; nl = pending.find('\n')) {
            on_line(std::string_view(pending).substr(0, nl));
            pending.erase(0, nl + 1);
        }
    }
    close(fds[0]);
    if (end.timed_out) { kill(pid, SIGKILL); }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (end.timed_out) { return end; }
    if (WIFSIGNALED(status)) {
        end.failure = "worker died (signal " + std::to_string(WTERMSIG(status)) + ")";
    } else if (WIFEXITED(status) && WEXITSTATUS(status) != 0) {
        end.failure = "worker exited with status " + std::to_string(WEXITSTATUS(status));
    }
    return end;
}

} // namespace blasius::command
