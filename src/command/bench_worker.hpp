// SPDX-License-Identifier: Apache-2.0
/**
 * @file bench_worker.hpp
 * @brief The blasius bench worker: times one provider at one index width,
 *        inside the subprocess the driver started for it.
 *
 * The driver (bench.cpp) starts one worker per provider and width,
 * with the provider named in the environment
 * (`BLASIUS_DENSE_<WIDTH>_PROVIDER`), no config file, and the thread count
 * pinned by the provider family's environment variable (ADR 0007: a distro
 * OpenBLAS can accept an in-process thread setting and silently ignore it).
 * The worker loads the Slot, checks that the named provider, not a fallback,
 * is Active, and times the workload through the ordinary prefixed BLASius
 * calls, so dispatch is part of what it measures, as it is for a Consumer.
 *
 * It reports on stdout, one line per fact, flushed as it goes so a driver
 * that has to stop a slow worker keeps what it already said:
 *
 *     provider <file name>\t<library path>
 *     unavailable <status>: <detail>
 *     cell <routine> <n> <best seconds>
 *     failed <routine> <n> info=<info>
 *     done
 */
#ifndef BLASIUS_COMMAND_BENCH_WORKER_HPP
#define BLASIUS_COMMAND_BENCH_WORKER_HPP

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace blasius::bench {

/** @brief The routines blasius bench knows, in the order the default workload runs them (ADR 0007). */
inline constexpr std::array<std::string_view, 5> kRoutines = {"dgemm", "dgetrf", "dgeqrf", "dsyevd", "dgesdd"};

/** @brief The matrix orders the default workload runs at. */
inline constexpr std::array<long, 3> kDefaultSizes = {64, 256, 1024};

/** @brief What one worker runs. */
struct worker_job {
    bool ilp64 = false;                /**< the index width: false for LP64 */
    std::vector<std::string> routines; /**< names from kRoutines */
    std::vector<long> sizes;           /**< matrix orders, smallest first */
    double budget_seconds = 0.0;       /**< wall time it may spend timing */
};

/**
 * @brief Run one worker: load, check, time and report on stdout.
 *
 * Cells run smallest size first, every routine at a size before the next
 * size. Each cell gets an equal share of the time that is left and repeats
 * its call while the next repetition fits in that share (at most a few
 * dozen times); it reports the best repetition. When the budget is spent the
 * remaining cells are not run, and the driver scores the provider as unable
 * to finish them.
 *
 * @param job What to run.
 * @return The process exit status: 0; what went wrong is in the `unavailable` and
 *         `failed` lines.
 */
[[nodiscard]] int run_worker(const worker_job& job);

} // namespace blasius::bench

#endif // BLASIUS_COMMAND_BENCH_WORKER_HPP
