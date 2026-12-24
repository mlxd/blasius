// SPDX-License-Identifier: Apache-2.0
/**
 * @file info.cpp
 * @brief `blasius info`: the providers found, the Active provider and where each setting came
 *        from, per Slot.
 *
 * It reports what a new process started from the same environment gets, through the public API
 * only:
 *
 * - settings and their sources come from `blasius::explain`, which opens no provider;
 * - the Active provider is what `blasius::get_slot_info` says in a worker that made the Slot's
 *   first use under the user's own configuration;
 * - a provider is found when a worker that names it, and allows no fallback, makes it Active.
 *
 * A provider that is missing, broken or crashes is therefore something to report, never a failure:
 * the exit status is 0.
 *
 * A worker handles one Slot and writes one line per fact, tab-separated:
 *
 *     active <provider name>\t<library path>
 *     failure <why the provider could not be used>
 *     warning <a Warning or Error BLASius logged>
 */
#include <algorithm>
#include <array>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "blasius/blasius.hpp"
#include "command.hpp"
#include "provider_presets.hpp"

namespace blasius::command {
namespace {

/** @brief One Slot, by its config key. */
struct slot_row {
    std::string_view key; /**< "dense.lp64" */
    blasius::slot slot;   /**< the Slot */
    blasius::width width; /**< its index width */
    bool dense;           /**< whether it is on the dense Surface */
};

/** @brief The Slots, in the order shown. */
constexpr std::array kSlots = {
    slot_row{.key = "dense.lp64",   .slot = blasius::dense_lp64,   .width = blasius::width::lp64,  .dense = true },
    slot_row{.key = "dense.ilp64",  .slot = blasius::dense_ilp64,  .width = blasius::width::ilp64, .dense = true },
    slot_row{.key = "sparse.lp64",  .slot = blasius::sparse_lp64,  .width = blasius::width::lp64,  .dense = false},
    slot_row{.key = "sparse.ilp64", .slot = blasius::sparse_ilp64, .width = blasius::width::ilp64, .dense = false},
};

/** @brief A configuration field and its config key (after the Slot's, for a per-Slot field). */
struct field_row {
    std::string_view key; /**< "provider" */
    blasius::field field; /**< the field */
};

/** @brief The per-Slot fields; the last, `auto_order`, is dense only. */
constexpr std::array kSlotFields = {
    field_row{.key = "provider",   .field = blasius::field::provider  },
    field_row{.key = "baseline",   .field = blasius::field::baseline  },
    field_row{.key = "auto_order", .field = blasius::field::auto_order},
};

/** @brief The process-wide fields that the environment or a config file can set. */
constexpr std::array kProcessFields = {
    field_row{.key = "threads",           .field = blasius::field::threads          },
    field_row{.key = "on_missing",        .field = blasius::field::on_missing       },
    field_row{.key = "sparse.on_missing", .field = blasius::field::sparse_on_missing},
    field_row{.key = "fortran.unserved",  .field = blasius::field::fortran_unserved },
    field_row{.key = "nancheck",          .field = blasius::field::nancheck         },
    field_row{.key = "row_major",         .field = blasius::field::row_major        },
    field_row{.key = "load",              .field = blasius::field::load             },
    field_row{.key = "log",               .field = blasius::field::log              },
    field_row{.key = "preload",           .field = blasius::field::preload          },
    field_row{.key = "default_width",     .field = blasius::field::default_width    },
    field_row{.key = "adapter_pin_libs",  .field = blasius::field::adapter_pin_libs },
};

/**
 * @brief Seconds one worker may take to open its provider.
 *
 * macOS scans a library for malware when it is first loaded: 11 s for the Shipped baseline on an
 * idle Intel Mac, and over a minute on a busy one.
 */
constexpr double kWorkerSeconds = 180.0;

/** @brief Print the help text. */
void usage(std::ostream& os) {
    os << "usage: blasius info\n"
          "\n"
          "Show, for dense and sparse at each index width, the Active provider a program started\n"
          "from this environment gets, where each setting came from, and the providers this\n"
          "machine has. Settings a program makes from code are not visible here.\n"
          "\n"
          "The exit status is 0 also when a provider is missing or can't be loaded.\n";
}

/** @brief `text` on one line, for the worker protocol and the report. */
std::string one_line(std::string_view text) {
    std::string out(text);
    std::ranges::replace(out, '\n', ' ');
    return out;
}

/** @brief The worker: make the Slot's first use and report it on stdout. */
int run_worker(const slot_row& row) {
    // Before anything reads the configuration, so what is wrong with a config file is reported too.
    // Flushed line by line, so a crash while the provider loads keeps the Warnings before it.
    (void)blasius::set_log_sink([](const blasius::log_record& r) {
        if (r.level == blasius::log_level::warning || r.level == blasius::log_level::error) {
            std::cout << "warning " << one_line(r.message) << '\n' << std::flush;
        }
    });
    (void)blasius::set_log("warning");
    if (row.dense) {
        (void)blasius::lookup("cblas_dgemm", row.width);
    } else {
        (void)blasius::sparse_provider_name(row.width);
    }
    const auto info = blasius::get_slot_info(row.slot);
    if (!info) { return 1; }
    if (info->active) { std::cout << "active " << info->provider_name.value_or("?") << '\t' << info->library_path.value_or("") << '\n'; }
    if (info->last_failure) { std::cout << "failure " << one_line(*info->last_failure) << '\n'; }
    std::cout << std::flush;
    return 0;
}

/** @brief What a worker said about its Slot. */
struct slot_report {
    std::optional<std::string> name;   /**< the Active provider; empty when there is none */
    std::string library;               /**< its library; empty for a built-in provider */
    std::string failure;               /**< why the provider could not be used, a crash or a timeout */
    std::vector<std::string> warnings; /**< what BLASius logged */
};

/** @brief Run a worker for one Slot in environment `env` and collect its report. */
slot_report ask_worker(const invocation& call, const slot_row& row, std::vector<std::string> env) {
    slot_report r;
    const auto end =
        run_worker_process(call, {"info", "--worker", std::string(row.key)}, std::move(env), kWorkerSeconds, [&](std::string_view line) {
            const auto space = line.find(' ');
            if (space == std::string_view::npos) { return; }
            const auto tag = line.substr(0, space);
            const auto rest = line.substr(space + 1);
            if (tag == "active") {
                const auto tab = rest.find('\t');
                r.name = std::string(rest.substr(0, tab));
                if (tab != std::string_view::npos) { r.library = std::string(rest.substr(tab + 1)); }
            } else if (tag == "failure") {
                r.failure = std::string(rest);
            } else if (tag == "warning") {
                r.warnings.emplace_back(rest);
            }
        });
    if (end.timed_out) {
        r.failure = "still loading after " + std::to_string(static_cast<int>(kWorkerSeconds)) + " s";
    } else if (!end.failure.empty()) {
        r.failure = end.failure + " while loading it";
    }
    if (end.timed_out || !end.failure.empty()) { r.name.reset(); }
    return r;
}

/** @brief Where a value came from, in words. */
std::string source_text(blasius::source source, const std::optional<std::string>& origin) {
    std::string at = origin.value_or("");
    switch (source) {
        case blasius::source::env: return "environment: " + at;
        case blasius::source::file: return "config file: " + at;
        case blasius::source::auto_: return "built-in table";
        case blasius::source::default_search: return "default";
        case blasius::source::application:
        case blasius::source::consumer_default: return "code"; // not reachable: this command sets nothing it reports
    }
    return at;
}

/** @brief Print one setting, where it came from, and the requests that lost to it. */
void print_setting(const std::string& key, blasius::field field, blasius::slot slot) {
    const auto p = blasius::explain(field, slot);
    if (!p) { return; }
    std::string value = p->value.value_or("");
    if (value.empty()) { value = "(empty)"; }
    std::cout << "    " << key << " = " << value << "  [" << source_text(p->source, p->origin) << "]\n";
    for (const auto& s : p->shadowed) {
        std::cout << "      not used: " << (s.value && !s.value->empty() ? *s.value + "  " : "") << '[' << source_text(s.source, s.origin)
                  << ']' << (s.detail ? ": " + one_line(*s.detail) : "") << '\n';
    }
}

/** @brief The provider words a Slot can be given on this platform. */
std::vector<std::string_view> words_for(const slot_row& row) {
    std::vector<std::string_view> out;
    if (!row.dense) { out.emplace_back("reference"); }
    for (const auto& p : presets::kProviders) {
        const auto* f = presets::find_facts(p.provider, kPlatform);
        if (f == nullptr || f->support != presets::Support::Supported) { continue; }
        const bool sparse = p.provider == presets::Provider::Mkl || p.provider == presets::Provider::Aocl; // those with a sparse Adapter
        if (row.dense || sparse) { out.push_back(p.word); }
    }
    return out;
}

/** @brief Print one Slot; the Warnings its worker logged are added to `warnings`, once each. */
void print_slot(const invocation& call, const slot_row& row, std::vector<std::string>& warnings) {
    // The user's own environment, except that BLASIUS_LOG=off would hide why a provider was passed over.
    auto own = environment();
    std::erase_if(own, [](const std::string& kv) { return kv.starts_with("BLASIUS_LOG="); });
    const slot_report active = ask_worker(call, row, std::move(own));
    std::cout << '\n' << row.key << "\n  Active provider: ";
    if (active.name) {
        std::cout << *active.name << (active.library.empty() ? "  (built in)" : "  " + active.library) << '\n';
    } else {
        std::cout << "none" << (active.failure.empty() ? "" : ": " + active.failure) << '\n';
    }
    for (const auto& w : active.warnings) {
        if (std::ranges::find(warnings, w) == warnings.end()) { warnings.push_back(w); }
    }

    std::cout << "  Settings:\n";
    for (const auto& f : kSlotFields) {
        if (row.dense || f.field != blasius::field::auto_order) {
            print_setting(std::string(row.key) + '.' + std::string(f.key), f.field, row.slot);
        }
    }

    std::cout << "  Providers:\n" << std::flush;
    for (const auto word : words_for(row)) {
        // No fallback, so an Active provider is the one named.
        auto env = environment_for(row.key, word);
        env.emplace_back("BLASIUS_ON_MISSING=abort");
        const slot_report r = ask_worker(call, row, std::move(env));
        std::cout << "    " << std::left << std::setw(18) << word;
        if (r.name) {
            std::cout << (r.library.empty() ? "built in" : r.library);
        } else {
            std::cout << "not available" << (r.failure.empty() ? "" : ": " + r.failure);
        }
        std::cout << '\n' << std::flush;
    }
}

/** @brief Print the library and which config file applies. */
void print_header() {
    const std::string library = library_path();
    std::cout << "BLASius " << blasius::version() << "\n  library:     " << (library.empty() ? "unknown" : library) << "\n  config file: ";
    const auto variable = config_variable();
    if (variable && variable->empty()) {
        std::cout << "none (BLASIUS_CONFIG is empty)\n";
        return;
    }
    const std::string file = variable ? *variable : default_config_file();
    std::error_code ec;
    std::cout << (file.empty() ? "none" : file) << (variable ? "  [BLASIUS_CONFIG]" : "")
              << (file.empty() || std::filesystem::exists(file, ec) ? "" : "  (no such file)") << '\n';
}

} // namespace

int run_info(const invocation& call) {
    if (call.args.size() == 2 && call.args[0] == "--worker") {
        const auto* const row = std::ranges::find(kSlots, call.args[1], &slot_row::key);
        return row != kSlots.end() ? run_worker(*row) : kUsage;
    }
    if (!call.args.empty()) {
        if (call.args[0] == "--help" || call.args[0] == "-h") {
            usage(std::cout);
            return 0;
        }
        std::cerr << "blasius info: unknown argument '" << call.args[0] << "' (see --help)\n";
        return kUsage;
    }

    // The workers report every Warning; here they would only repeat on stderr.
    (void)blasius::set_log_sink([](const blasius::log_record&) {});

    print_header();
    std::vector<std::string> warnings;
    for (const auto& row : kSlots) {
        print_slot(call, row, warnings);
    }
    std::cout << "\nProcess-wide\n  Settings:\n";
    for (const auto& f : kProcessFields) {
        print_setting(std::string(f.key), f.field, blasius::dense_lp64);
    }
    if (!warnings.empty()) {
        std::cout << "\nWarnings\n";
        for (const auto& w : warnings) {
            std::cout << "  " << w << '\n';
        }
    }
    return 0;
}

} // namespace blasius::command
