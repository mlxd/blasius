// SPDX-License-Identifier: Apache-2.0
/**
 * @file bench_rank.hpp
 * @brief blasius bench's pure logic: scoring, the 5% ranking rule and the
 *        config lines it prints and writes.
 *
 * blasius bench (ADR 0007) times each provider it can find
 * in its own subprocess, one index width at a time. This header holds
 * everything that turns those timings into a Best-available search order,
 * with no process, clock or file access, so the unit tests can drive it with
 * made-up numbers:
 *
 * - **Score.** A provider's score is the geometric mean of its best time per
 *   cell (one routine at one size), over the cells the Baseline provider
 *   completed. Lower is faster. A provider that did not complete one of those
 *   cells (it ran out of its share of the time budget) scores +infinity.
 * - **Ranking.** The list starts in table order: the words of the effective
 *   `auto_order` (the compiled-in table unless configuration overrides it),
 *   then the Baseline provider, then every other provider in preset order. A
 *   provider then moves ahead of the one before it only if it beats it by at
 *   least 5% (ADR 0007); otherwise the table order holds. So a word outside
 *   the table has to beat the Baseline provider by 5% to earn a place, which
 *   is how `openblas`, `scipy-openblas` and `netlib` get one.
 * - **Drop.** Providers ranked below the Baseline provider are dropped; the
 *   rest, best first, are the `auto_order` for that width.
 * - **Config lines.** `dense.<width>.provider = "auto"` and
 *   `dense.<width>.auto_order = [...]` per width, and the line-preserving
 *   rewrite of a blasius.toml that replaces only those lines (through the
 *   blasius.toml line-preserving writer).
 */
#ifndef BLASIUS_COMMAND_BENCH_RANK_HPP
#define BLASIUS_COMMAND_BENCH_RANK_HPP

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "expected.hpp"

namespace blasius::bench {

/** @brief The margin a provider must beat the one ranked before it by to move ahead of it (ADR 0007). */
inline constexpr double kMargin = 0.05;

/** @brief One cell of the workload: a routine at a matrix size. */
struct cell {
    std::string routine; /**< e.g. "dgemm" */
    long size = 0;       /**< the matrix order n */
    friend auto operator<=>(const cell&, const cell&) = default;
};

/** @brief Best time per cell, in seconds, as one provider's worker reported them. */
using cell_times = std::map<cell, double>;

/**
 * @brief The score of one provider: the geometric mean of its times over the
 *        Baseline provider's completed cells.
 *
 * @param times    The provider's best time per cell.
 * @param baseline The Baseline provider's best time per cell; its cells are
 *                 the ones that count.
 * @return Seconds (lower is faster); +infinity when the provider lacks one of
 *         those cells; nullopt when the Baseline provider completed none, so
 *         nothing can be compared.
 */
[[nodiscard]] std::optional<double> score(const cell_times& times, const cell_times& baseline);

/** @brief One measured provider of one width, as ranking sees it. */
struct candidate {
    std::string name;      /**< the provider word, or the Baseline provider's spec text */
    bool baseline = false; /**< whether it is the Baseline provider */
    double score = 0.0;    /**< from score(); lower is faster */
};

/**
 * @brief Put measured providers in table order.
 *
 * The words of `table` that were measured come first, in table order, then
 * the Baseline provider, then every other provider in the order given.
 *
 * @param measured Every measured provider, the Baseline provider among them,
 *                 in preset order.
 * @param table    The effective `auto_order` for the width.
 * @return The same providers, in table order.
 */
[[nodiscard]] std::vector<candidate> table_order(const std::vector<candidate>& measured, const std::vector<std::string>& table);

/**
 * @brief Apply the 5% rule to a list in table order.
 *
 * Neighbours swap while the later one beats the earlier by at least `margin`
 * (its score at most the earlier's divided by 1 + margin). Every swap puts a
 * strictly faster provider first, so the passes end; afterwards no provider
 * beats the one before it by the margin, and providers closer than that keep
 * the table order.
 *
 * @param[in,out] list   Providers in table order; reordered in place.
 * @param         margin The fraction to beat by.
 */
void apply_margin_rule(std::vector<candidate>& list, double margin = kMargin);

/** @brief The outcome of ranking one width. */
struct ranking {
    std::vector<candidate> order;     /**< every measured provider, best first, the Baseline provider included */
    std::vector<std::string> kept;    /**< the providers ranked above the Baseline provider: the `auto_order` */
    std::vector<std::string> dropped; /**< the providers ranked below it */
};

/**
 * @brief Rank one width: table_order(), apply_margin_rule(), then drop what
 *        is below the Baseline provider.
 *
 * @param measured Every measured provider in preset order, exactly one of
 *                 them the Baseline provider.
 * @param table    The effective `auto_order` for the width.
 * @param margin   The fraction to beat by.
 * @return The ranking.
 */
[[nodiscard]] ranking rank(const std::vector<candidate>& measured, const std::vector<std::string>& table, double margin = kMargin);

/** @brief The order written for one width. */
struct width_order {
    std::string width;              /**< "lp64" or "ilp64" */
    std::vector<std::string> words; /**< the ranked `auto_order`, best first */
};

/**
 * @brief The config lines for the ranked widths, one `key = value` per line.
 *
 * @param orders The ranked order of each width.
 * @return `dense.<width>.provider = "auto"` and `dense.<width>.auto_order =
 *         [...]` for each width, newline-terminated.
 */
[[nodiscard]] std::string config_lines(const std::vector<width_order>& orders);

/**
 * @brief Rewrite blasius.toml text so `auto` uses the ranked orders.
 *
 * Only the `dense.<width>.provider` and `dense.<width>.auto_order` lines of
 * the ranked widths change; every other line and comment keeps its bytes
 * (blasius::toml::rewrite). A missing key is appended. A provider line that
 * already says `auto`, with keys or without (`auto,threading=serial`), keeps
 * its value.
 *
 * @param text   The file's current contents ("" for a new file).
 * @param orders The ranked order of each width.
 * @return The new text, or an error message when `text` is not a blasius.toml
 *         the writer accepts.
 */
[[nodiscard]] expected<std::string, std::string> rewrite_config(std::string_view text, const std::vector<width_order>& orders);

} // namespace blasius::bench

#endif // BLASIUS_COMMAND_BENCH_RANK_HPP
