// SPDX-License-Identifier: Apache-2.0
/**
 * @file command.hpp
 * @brief The subcommands of `blasius`, and what they share: the platform, where
 *        this executable and libblasius are, and running a worker subprocess.
 *
 * Each subcommand opens providers only in worker subprocesses, which are this
 * same executable run with a hidden `--worker` flag. A provider that crashes,
 * hangs or refuses to share a process with another then costs one line of
 * output, not the command.
 */
#ifndef BLASIUS_COMMAND_COMMAND_HPP
#define BLASIUS_COMMAND_COMMAND_HPP

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "provider_presets.hpp"

namespace blasius::command {

/** @brief The platform this build runs on, for the preset table. */
inline constexpr presets::Platform kPlatform =
#if defined(__APPLE__) && defined(__aarch64__)
    presets::Platform::MacosArm64;
#elif defined(__APPLE__)
    presets::Platform::MacosX8664;
#elif defined(__aarch64__)
    presets::Platform::LinuxAarch64;
#else
    presets::Platform::LinuxX8664;
#endif

/** @brief Exit status for a usage error. */
inline constexpr int kUsage = 2;

/** @brief What a subcommand gets from the command line. */
struct invocation {
    std::vector<std::string_view> args; /**< the arguments after the subcommand's name */
    std::vector<std::string> discovery; /**< `--discovery-dir` entries, to hand on to workers */
};

/**
 * @brief `blasius bench`: rank the providers (bench.cpp).
 * @param call Its arguments.
 * @return The process exit status.
 */
[[nodiscard]] int run_bench(const invocation& call);

/**
 * @brief `blasius info`: report the providers and settings (info.cpp).
 * @param call Its arguments.
 * @return The process exit status: 0 whatever the providers do.
 */
[[nodiscard]] int run_info(const invocation& call);

/** @brief The path of the libblasius this process uses, or empty when unknown or relative. */
[[nodiscard]] std::string library_path();

/** @brief The file config discovery reads next to libblasius, or empty when library_path() is. */
[[nodiscard]] std::string default_config_file();

/** @brief `BLASIUS_CONFIG` as set in the environment (it may be empty), or nullopt when unset. */
[[nodiscard]] std::optional<std::string> config_variable();

/** @brief This process's environment, as NAME=VALUE entries. */
[[nodiscard]] std::vector<std::string> environment();

/**
 * @brief The environment for loading one named provider whatever the user configured: this one
 *        without any `BLASIUS_*` variable, no config file, and `provider` named for `slot`.
 * @param slot     The Slot's config key ("dense.lp64").
 * @param provider The provider, as spec text.
 */
[[nodiscard]] std::vector<std::string> environment_for(std::string_view slot, std::string_view provider);

/** @brief How a worker subprocess ended. */
struct worker_end {
    bool timed_out = false; /**< stopped at the time limit; the lines it wrote before still counted */
    std::string failure;    /**< a failed start, a signal or a non-zero exit; empty otherwise */
};

/**
 * @brief Run this executable as a worker to completion, handing each line of its stdout to `on_line`.
 * @param call    The invocation, whose discovery entries are handed on.
 * @param args    The worker's arguments, from the subcommand's name on.
 * @param env     Its environment.
 * @param seconds The time limit; a worker still running then is killed.
 * @param on_line Called with each complete line, without its newline.
 * @return How it ended.
 */
[[nodiscard]] worker_end run_worker_process(const invocation& call, const std::vector<std::string>& args, std::vector<std::string> env,
                                            double seconds, const std::function<void(std::string_view)>& on_line);

} // namespace blasius::command

#endif // BLASIUS_COMMAND_COMMAND_HPP
