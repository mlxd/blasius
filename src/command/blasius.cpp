// SPDX-License-Identifier: Apache-2.0
/**
 * @file blasius.cpp
 * @brief The `blasius` command: picks the subcommand, `info` or `bench`.
 */
#include "blasius/blasius.h"

#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "blasius_private.h"
#include "command.hpp"

namespace {

using blasius::command::invocation;
using blasius::command::kUsage;

/** @brief Print the help text. */
void usage(std::ostream& os) {
    os << "usage: blasius <command> [options]\n"
          "\n"
          "  info       show the providers found, the Active provider and where each setting came from\n"
          "  bench      rank the providers this machine has, and with --write configure the order\n"
          "  run        run a Python program with NumPy and SciPy served by BLASius; only with the\n"
          "             Python package, whose `blasius` command and `python -m blasius` have it\n"
          "\n"
          "  --help     show this text; `blasius <command> --help` shows a command's options\n"
          "  --version  show the version\n";
}

/**
 * @brief Hand one `--discovery-dir WORD:WIDTH:DIR` entry to provider discovery.
 *
 * The wheel's console script passes these, so a provider that only `import blasius` can locate is
 * found here too.
 *
 * @return Whether the entry was well formed; one that discovery refuses is only reported.
 */
bool add_discovery_dir(const std::string& entry) {
    const auto first = entry.find(':');
    const auto second = first == std::string::npos ? std::string::npos : entry.find(':', first + 1);
    if (second == std::string::npos) {
        std::cerr << "blasius: --discovery-dir wants WORD:WIDTH:DIR, not '" << entry << "'\n";
        return false;
    }
    const std::string word = entry.substr(0, first);
    const blasius_width width = entry.substr(first + 1, second - first - 1) == "ilp64" ? BLASIUS_WIDTH_ILP64 : BLASIUS_WIDTH_LP64;
    // The directory is the rest, which may itself hold ':'.
    if (blasius_private_set_discovery_dir(word.c_str(), width, entry.c_str() + second + 1) != BLASIUS_STATUS_OK) {
        std::cerr << "blasius: discovery refused '" << entry << "'\n";
    }
    return true;
}

} // namespace

/** @brief Parse up to the subcommand's name and run it. */
int main(int argc, char** argv) {
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    invocation call;
    std::size_t i = 0;
    for (; i + 1 < args.size() && args[i] == "--discovery-dir"; i += 2) {
        call.discovery.emplace_back(args[i + 1]);
        if (!add_discovery_dir(call.discovery.back())) { return kUsage; }
    }
    if (i == args.size()) {
        usage(std::cerr);
        return kUsage;
    }
    const std::string_view name = args[i];
    call.args.assign(args.begin() + static_cast<std::ptrdiff_t>(i) + 1, args.end());
    if (name == "info") { return blasius::command::run_info(call); }
    if (name == "bench") { return blasius::command::run_bench(call); }
    if (name == "run") {
        std::cerr << "blasius: 'run' needs the Python package: python -m blasius run <script>\n";
        return kUsage;
    }
    if (name == "--help" || name == "-h") {
        usage(std::cout);
        return 0;
    }
    if (name == "--version") {
        std::cout << "blasius " << blasius_version() << "\n";
        return 0;
    }
    std::cerr << "blasius: unknown command '" << name << "' (see --help)\n";
    return kUsage;
}
