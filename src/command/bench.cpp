// SPDX-License-Identifier: Apache-2.0
/**
 * @file bench.cpp
 * @brief `blasius bench`: rank the providers this machine has and, only when
 *        asked, write an `auto` configuration (ADR 0007).
 *
 * The driver, for each index width:
 *
 * 1. asks libblasius, through `blasius_explain`, for the Baseline provider
 *    and the effective `auto_order` (the table order ties fall back on);
 * 2. starts one worker subprocess per provider (bench_worker.hpp): the
 *    Baseline provider, then every provider word this platform has, in
 *    preset order. Each runs with the provider named in its environment, no
 *    config file and no other `BLASIUS_*` variable, and its thread count
 *    pinned by its family's variable: `OPENBLAS_NUM_THREADS` (OpenBLAS
 *    pthreads, the Shipped baseline), `MKL_NUM_THREADS` (MKL) or
 *    `OMP_NUM_THREADS` (the OpenMP family). AOCL and Accelerate run at their
 *    own default count, and the table says so;
 * 3. ranks what the workers report (bench_rank.hpp) and prints the order.
 *
 * It always prints the config lines. `--write` puts them in the file that
 * discovery step (2) reads, `<dir of libblasius>/../etc/blasius/blasius.toml`
 * or in `--write=PATH`, replacing only the
 * `dense.<width>.provider` and `dense.<width>.auto_order` lines. When the
 * target can't be written, it fails and prints the lines to add by hand.
 *
 * The workers are this same executable, run with `bench --worker` (command.hpp).
 */
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <sched.h>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include "bench_rank.hpp"
#include "bench_worker.hpp"
#include "blasius/blasius.h"
#include "blasius/blasius_config.h"
#include "command.hpp"
#include "provider_presets.hpp"

namespace fs = std::filesystem;
namespace presets = blasius::presets;

namespace blasius::bench {
namespace {

using command::invocation;
using command::kPlatform;
using command::kUsage;

/** @brief The command line, parsed. */
struct options {
    bool help = false;                  /**< --help given: print the usage, and nothing else */
    bool worker = false;                /**< run as a worker (internal) */
    bool write = false;                 /**< --write given */
    std::string write_path;             /**< --write=PATH; empty for discovery's file */
    std::vector<std::string> routines;  /**< --routines */
    std::vector<long> sizes;            /**< --sizes */
    double budget = 60.0;               /**< --budget, seconds per width */
    int threads = 0;                    /**< --threads; 0 for every CPU this process may run on */
    std::vector<std::string> widths;    /**< --widths */
    std::vector<std::string> providers; /**< --providers; empty for every word of this platform */
    std::string worker_width = "lp64";  /**< --width (worker) */
};

/** @brief Split comma-separated text, dropping empty items. */
std::vector<std::string> split(std::string_view text) {
    std::vector<std::string> out;
    while (!text.empty()) {
        const auto comma = text.find(',');
        const auto item = text.substr(0, comma);
        if (!item.empty()) { out.emplace_back(item); }
        if (comma == std::string_view::npos) { break; }
        text.remove_prefix(comma + 1);
    }
    return out;
}

/** @brief Print the help text. */
void usage(std::ostream& os) {
    os << "usage: blasius bench [--write[=PATH]] [--routines LIST] [--sizes LIST] [--budget SECONDS]\n"
          "                     [--threads N] [--widths LIST] [--providers LIST]\n"
          "\n"
          "Rank the BLAS/LAPACK providers this machine has, per index width, and print the\n"
          "Best-available search order (provider = \"auto\") as blasius.toml lines.\n"
          "\n"
          "  --write          also write the lines to the configuration file of this installation\n"
          "                   (<dir of libblasius>/../etc/blasius/blasius.toml unless built otherwise),\n"
          "                   replacing only dense.<width>.provider and dense.<width>.auto_order\n"
          "  --write=PATH     write them to PATH instead\n"
          "  --routines LIST  routines to time (default dgemm,dgetrf,dgeqrf,dsyevd,dgesdd)\n"
          "  --sizes LIST     matrix orders (default 64,256,1024)\n"
          "  --budget SECONDS time to spend per width, shared by its providers (default 60)\n"
          "  --threads N      thread count each provider is pinned to (default: the CPUs this\n"
          "                   process may run on)\n"
          "  --widths LIST    lp64, ilp64 or both (default lp64,ilp64)\n"
          "  --providers LIST provider words to try (default: every word this platform has)\n"
          "\n"
          "The score reflects this fixed workload, not your program's.\n";
}

/** @brief Parse the arguments; nullopt (after a message) on a usage error. */
std::optional<options> parse_args(const std::vector<std::string_view>& args) {
    options o;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view a = args[i];
        const auto value = [&]() -> std::optional<std::string_view> {
            if (i + 1 >= args.size()) {
                std::cerr << "blasius bench: " << a << " needs a value\n";
                return std::nullopt;
            }
            return args[++i];
        };
        if (a == "--help" || a == "-h") {
            o.help = true;
            return o;
        }
        if (a == "--worker") {
            o.worker = true;
        } else if (a == "--write") {
            o.write = true;
        } else if (a.starts_with("--write=")) {
            o.write = true;
            o.write_path = a.substr(8);
            if (o.write_path.empty()) {
                std::cerr << "blasius bench: --write= needs a path\n";
                return std::nullopt;
            }
        } else if (a == "--routines" || a == "--sizes" || a == "--budget" || a == "--threads" || a == "--widths" || a == "--providers" ||
                   a == "--width") {
            const auto v = value();
            if (!v) { return std::nullopt; }
            if (a == "--routines") {
                o.routines = split(*v);
            } else if (a == "--widths") {
                o.widths = split(*v);
            } else if (a == "--providers") {
                o.providers = split(*v);
            } else if (a == "--width") {
                o.worker_width = *v;
            } else if (a == "--budget") {
                char* end = nullptr;
                const std::string s(*v);
                o.budget = std::strtod(s.c_str(), &end);
                // A worker may get 0: it then only checks that its provider loads.
                const bool in_range = o.budget > 0.0 || (o.budget == 0.0 && o.worker);
                if (end == s.c_str() || *end != '\0' || !in_range) {
                    std::cerr << "blasius bench: --budget wants a positive number of seconds\n";
                    return std::nullopt;
                }
            } else if (a == "--threads") {
                const auto r = std::from_chars(v->data(), v->data() + v->size(), o.threads);
                if (r.ec != std::errc{} || r.ptr != v->data() + v->size() || o.threads < 1) {
                    std::cerr << "blasius bench: --threads wants a positive integer\n";
                    return std::nullopt;
                }
            } else { // --sizes
                for (const auto& s : split(*v)) {
                    long n = 0;
                    const auto r = std::from_chars(s.data(), s.data() + s.size(), n);
                    if (r.ec != std::errc{} || r.ptr != s.data() + s.size() || n < 1) {
                        std::cerr << "blasius bench: --sizes wants positive integers, not '" << s << "'\n";
                        return std::nullopt;
                    }
                    o.sizes.push_back(n);
                }
            }
        } else {
            std::cerr << "blasius bench: unknown argument '" << a << "' (see --help)\n";
            return std::nullopt;
        }
    }
    if (o.routines.empty()) { o.routines.assign(kRoutines.begin(), kRoutines.end()); }
    for (const auto& r : o.routines) {
        if (std::ranges::find(kRoutines, r) == kRoutines.end()) {
            std::cerr << "blasius bench: unknown routine '" << r << "' (known: dgemm, dgetrf, dgeqrf, dsyevd, dgesdd)\n";
            return std::nullopt;
        }
    }
    if (o.sizes.empty()) { o.sizes.assign(kDefaultSizes.begin(), kDefaultSizes.end()); }
    std::ranges::sort(o.sizes);
    if (o.widths.empty()) { o.widths = {"lp64", "ilp64"}; }
    for (const auto& w : o.widths) {
        if (w != "lp64" && w != "ilp64") {
            std::cerr << "blasius bench: --widths takes lp64 and ilp64, not '" << w << "'\n";
            return std::nullopt;
        }
    }
    return o;
}

/** @brief The facts of a provider word on this platform, or null. */
const presets::ProviderFacts* facts_of(std::string_view word) {
    for (const auto& p : presets::kProviders) {
        if (p.word == word) { return presets::find_facts(p.provider, kPlatform); }
    }
    return nullptr;
}

/**
 * @brief The environment variable that pins a provider family's thread count,
 *        or empty when blasius bench leaves it at its own default.
 *
 * AOCL and Accelerate have no thread-count variable mapped here, so they keep
 * their own default; netlib is sequential.
 */
std::string_view thread_variable(presets::ThreadControl tc) {
    switch (tc) {
        case presets::ThreadControl::Openblas: return "OPENBLAS_NUM_THREADS";
        case presets::ThreadControl::Mkl: return "MKL_NUM_THREADS";
        case presets::ThreadControl::Openmp: return "OMP_NUM_THREADS";
        case presets::ThreadControl::Aocl:
        case presets::ThreadControl::Accelerate:
        case presets::ThreadControl::None: return {};
    }
    return {};
}

/** @brief The word of spec text (its text before the first comma), when it names a provider word. */
std::string_view word_of(std::string_view spec) { return spec.substr(0, spec.find(',')); }

/** @brief The CPUs this process may run on (its affinity mask), at least 1. */
int cpus_allowed() {
#ifdef __linux__
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) == 0) { return std::max(1, CPU_COUNT(&set)); }
#endif
    return static_cast<int>(std::max(1U, std::thread::hardware_concurrency()));
}

/** @brief A field's resolved value, as `blasius_explain` gives it. */
std::optional<std::string> explain_value(blasius_field field, blasius_slot slot) {
    std::vector<char> buf(4096);
    blasius_provenance prov{};
    std::size_t needed = 0;
    blasius_status st = blasius_explain(field, slot, &prov, buf.data(), buf.size(), &needed);
    if (st == BLASIUS_STATUS_BUFFER_TOO_SMALL) {
        buf.resize(needed);
        st = blasius_explain(field, slot, &prov, buf.data(), buf.size(), &needed);
    }
    if (st != BLASIUS_STATUS_OK || prov.value == nullptr) { return std::nullopt; }
    return std::string(prov.value);
}

/** @brief What a worker reported. */
struct report {
    std::string name;        /**< the provider word, or the Baseline provider's spec */
    bool baseline = false;   /**< the Baseline provider */
    std::string thread_var;  /**< the variable that pinned it; empty when not pinned */
    std::string library;     /**< `provider` line: the library it loaded */
    std::string unavailable; /**< `unavailable` line: why not */
    std::string failure;     /**< a failed call, a crash or a timeout */
    cell_times times;        /**< `cell` lines */
};

/** @brief Read one `cell`/`failed`/`provider`/`unavailable` line into `r`. */
void take_line(std::string_view line, report& r) {
    const auto rest = [&](std::string_view tag) { return line.substr(tag.size()); };
    if (line.starts_with("provider ")) {
        const auto body = rest("provider ");
        const auto tab = body.find('\t');
        r.library = std::string(tab == std::string_view::npos ? body : body.substr(tab + 1));
    } else if (line.starts_with("unavailable ")) {
        r.unavailable = rest("unavailable ");
    } else if (line.starts_with("failed ")) {
        r.failure = std::string(rest("failed "));
    } else if (line.starts_with("cell ")) {
        std::istringstream in{std::string(rest("cell "))};
        cell c;
        double t = 0.0;
        if (in >> c.routine >> c.size >> t) { r.times[c] = t; }
    }
}

/**
 * @brief Run one worker to completion and collect its report.
 *
 * @param call    The invocation.
 * @param o       The options; the workload is passed on.
 * @param width   "lp64" or "ilp64".
 * @param spec    The provider to name, as spec text.
 * @param threads The count to pin.
 * @param budget  The worker's share of the width's budget, in seconds.
 * @param[in,out] r Where the report goes; `name`, `baseline` and `thread_var` are already set.
 */
void run_one(const invocation& call, const options& o, const std::string& width, const std::string& spec, int threads, double budget,
             report& r) {
    std::vector<std::string> args = {"bench", "--worker", "--width", width, "--budget", std::to_string(budget)};
    std::string joined;
    for (const auto& x : o.routines) {
        joined += (joined.empty() ? "" : ",") + x;
    }
    args.insert(args.end(), {"--routines", joined});
    joined.clear();
    for (const auto x : o.sizes) {
        joined += (joined.empty() ? "" : ",") + std::to_string(x);
    }
    args.insert(args.end(), {"--sizes", joined});

    // The worker's environment also loses the family's own thread variable before the count is pinned.
    auto env = command::environment_for("dense." + width, spec);
    if (!r.thread_var.empty()) {
        std::erase_if(env, [&](const std::string& kv) { return kv.starts_with(r.thread_var + "="); });
        env.push_back(r.thread_var + "=" + std::to_string(threads));
    }

    // A worker that overruns its share by far is stopped: its finished cells count, and the rest
    // score as not finished.
    auto end =
        command::run_worker_process(call, args, std::move(env), (3.0 * budget) + 30.0, [&](std::string_view line) { take_line(line, r); });
    if (!end.failure.empty()) { r.failure = std::move(end.failure); }
}

/** @brief Format seconds for the table. */
std::string seconds_text(double s) {
    if (!std::isfinite(s)) { return "incomplete"; }
    std::ostringstream os;
    os << std::fixed << std::setprecision(s < 1e-3 ? 1 : 2);
    if (s < 1e-3) {
        os << s * 1e6 << " us";
    } else if (s < 1.0) {
        os << s * 1e3 << " ms";
    } else {
        os << s << " s";
    }
    return os.str();
}

/** @brief How one width ended. */
struct width_result {
    /** @brief Ranked; skipped because the build has no Baseline provider at this width; or failed. */
    enum class outcome : std::uint8_t { ranked, skipped, failed };
    outcome how = outcome::failed;  /**< how it ended */
    std::vector<std::string> words; /**< the ranked `auto_order` when ranked */
};

/** @brief Measure, rank and print one width. */
width_result bench_width(const invocation& call, const options& o, const std::string& width, int threads,
                         const std::vector<std::string>& words) {
    const blasius_slot slot = width == "ilp64" ? BLASIUS_DENSE_ILP64 : BLASIUS_DENSE_LP64;
    const auto baseline_spec = explain_value(BLASIUS_FIELD_BASELINE, slot);
    const auto table_text = explain_value(BLASIUS_FIELD_AUTO_ORDER, slot);
    std::cout << "\ndense." << width << "\n";
    if (!baseline_spec || baseline_spec->empty()) {
        std::cout << "  no Baseline provider to compare with; not ranked\n";
        return {};
    }
    const std::vector<std::string> table = split(table_text.value_or(""));

    std::vector<report> reports;
    reports.push_back({.name = *baseline_spec, .baseline = true});
    for (const auto& w : words) {
        if (w != word_of(*baseline_spec)) { reports.push_back({.name = w}); }
    }
    // First see which providers load (a worker with no budget times nothing),
    // so the budget is shared only by the ones that do.
    std::size_t available = 0;
    for (auto& r : reports) {
        const auto* f = facts_of(word_of(r.name));
        r.thread_var = f != nullptr ? std::string(thread_variable(f->thread_control)) : std::string{};
        run_one(call, o, width, r.name, threads, 0.0, r);
        available += r.unavailable.empty() && r.failure.empty() ? 1 : 0;
    }
    const report& base = reports.front();
    if (!base.unavailable.empty()) {
        std::cout << "  the Baseline provider (" << base.name << ") is not available at this width (" << base.unavailable << "); skipped\n";
        return {.how = width_result::outcome::skipped, .words = {}};
    }
    const double share = o.budget / static_cast<double>(std::max<std::size_t>(available, 1));
    for (auto& r : reports) {
        if (r.unavailable.empty() && r.failure.empty()) { run_one(call, o, width, r.name, threads, share, r); }
    }
    if (!base.failure.empty() || base.times.empty()) {
        std::cout << "  the Baseline provider (" << base.name
                  << ") could not be measured: " << (!base.failure.empty() ? base.failure : "no cell finished in the budget")
                  << "; not ranked\n";
        return {};
    }
    std::vector<candidate> measured;
    for (const auto& r : reports) {
        if (!r.unavailable.empty() || !r.failure.empty()) { continue; }
        measured.push_back({.name = r.name, .baseline = r.baseline, .score = score(r.times, base.times).value_or(INFINITY)});
    }
    const ranking ranked = rank(measured, table);
    const double base_score = score(base.times, base.times).value_or(1.0);

    std::cout << "  " << std::left << std::setw(6) << "rank" << std::setw(20) << "provider" << std::setw(13) << "score" << std::setw(13)
              << "vs baseline" << std::setw(26) << "threads" << "library\n";
    const auto find_report = [&](const std::string& name) -> const report& {
        return *std::ranges::find_if(reports, [&](const report& r) { return r.name == name; });
    };
    int pos = 0;
    bool below = false;
    for (const auto& c : ranked.order) {
        const report& r = find_report(c.name);
        std::string mark;
        if (c.baseline) {
            below = true;
            mark = "base";
        } else {
            mark = below ? "-" : std::to_string(++pos);
        }
        std::ostringstream speed;
        if (std::isfinite(c.score)) { speed << std::fixed << std::setprecision(2) << base_score / c.score << "x"; }
        std::string note;
        if (c.baseline) {
            note = "  (Baseline provider)";
        } else if (below) {
            note = "  (dropped: not above the Baseline provider)";
        }
        std::cout << "  " << std::left << std::setw(6) << mark << std::setw(20) << c.name << std::setw(13) << seconds_text(c.score)
                  << std::setw(13) << speed.str() << std::setw(26)
                  << (r.thread_var.empty() ? "own default (not pinned)" : r.thread_var + "=" + std::to_string(threads)) << r.library << note
                  << "\n";
    }
    for (const auto& r : reports) {
        if (!r.unavailable.empty()) {
            std::cout << "  " << std::left << std::setw(6) << "." << std::setw(20) << r.name << "not available: " << r.unavailable << "\n";
        } else if (!r.failure.empty()) {
            std::cout << "  " << std::left << std::setw(6) << "x" << std::setw(20) << r.name << "failed: " << r.failure << "\n";
        }
    }
    return {.how = width_result::outcome::ranked, .words = ranked.kept};
}

/** @brief Write `lines` into the target of --write; false (after messages) when it can't. */
bool write_config(const options& o, const std::vector<width_order>& orders) {
    std::string target = o.write_path;
    if (target.empty()) {
        target = command::default_config_file();
        if (target.empty()) {
            std::cerr << "blasius bench: cannot tell where libblasius is, so there is no default file to write; use --write=PATH\n";
            return false;
        }
    }
    const auto by_hand = [&](const std::string& why) {
        std::cerr << "blasius bench: cannot write " << target << ": " << why << "\n"
                  << "Add these lines to it by hand:\n\n"
                  << config_lines(orders);
        return false;
    };
    std::string text;
    std::error_code ec;
    if (fs::exists(target, ec)) {
        std::ifstream in(target, std::ios::binary);
        if (!in) { return by_hand("cannot read it"); }
        std::ostringstream ss;
        ss << in.rdbuf();
        text = ss.str();
    }
    const auto updated = rewrite_config(text, orders);
    if (!updated) { return by_hand("it is not a blasius.toml this tool can edit (" + updated.error() + ")"); }
    fs::create_directories(fs::path(target).parent_path(), ec);
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    if (!out) { return by_hand(std::generic_category().message(errno)); }
    out << *updated;
    out.close();
    if (!out) { return by_hand("the write failed"); }
    std::cout << "\nWrote " << target << "\n";
    if (const auto variable = command::config_variable()) {
        std::cout << "Note: BLASIUS_CONFIG is set ('" << *variable << "'), and it is read instead of that file.\n";
    }
    return true;
}

/** @brief The driver: every width, then the lines, then --write. */
int run_driver(const invocation& call, const options& o) {
    std::vector<std::string> words;
    for (const auto& p : presets::kProviders) {
        const auto* f = presets::find_facts(p.provider, kPlatform);
        if (p.provider == presets::Provider::ShippedBaseline || f == nullptr || f->support != presets::Support::Supported) { continue; }
        if (o.providers.empty() || std::ranges::find(o.providers, p.word) != o.providers.end()) { words.emplace_back(p.word); }
    }
    for (const auto& w : o.providers) {
        if (std::ranges::find(words, w) == words.end()) {
            std::cerr << "blasius bench: '" << w << "' is not a provider word on this platform\n";
            return kUsage;
        }
    }
    const int threads = o.threads > 0 ? o.threads : cpus_allowed();

    std::string routines;
    for (const auto& r : o.routines) {
        routines += (routines.empty() ? "" : ",") + r;
    }
    std::string sizes;
    for (const auto s : o.sizes) {
        sizes += (sizes.empty() ? "" : ",") + std::to_string(s);
    }
    std::cout << "blasius bench: " << threads << " threads; routines " << routines << "; sizes " << sizes << "; budget " << o.budget
              << " s per width\n";

    std::vector<width_order> orders;
    bool failed = false;
    for (const auto& w : o.widths) {
        auto result = bench_width(call, o, w, threads, words);
        if (result.how == width_result::outcome::ranked) {
            orders.push_back({.width = w, .words = std::move(result.words)});
        } else {
            failed = failed || result.how == width_result::outcome::failed;
        }
    }

    std::cout << "\nConfig lines (blasius.toml):\n" << config_lines(orders);
    if (failed || orders.empty()) {
        std::cerr << "blasius bench: " << (failed ? "a width could not be ranked" : "no width could be ranked")
                  << (o.write ? "; nothing written" : "") << "\n";
        return 1;
    }
    if (o.write && !write_config(o, orders)) { return 1; }
    return 0;
}

} // namespace
} // namespace blasius::bench

int blasius::command::run_bench(const invocation& call) {
    const auto o = bench::parse_args(call.args);
    if (!o) { return kUsage; }
    if (o->help) {
        bench::usage(std::cout);
        return 0;
    }
    if (o->worker) {
        return bench::run_worker({
            .ilp64 = o->worker_width == "ilp64",
            .routines = o->routines,
            .sizes = o->sizes,
            .budget_seconds = o->budget,
        });
    }
    return bench::run_driver(call, *o);
}
