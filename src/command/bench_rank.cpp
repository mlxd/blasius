// SPDX-License-Identifier: Apache-2.0
/**
 * @file bench_rank.cpp
 * @brief Scoring, the 5% ranking rule and the config lines of blasius bench
 *        (see bench_rank.hpp).
 */
#include "bench_rank.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

#include "blasius_toml.hpp"

namespace blasius::bench {

std::optional<double> score(const cell_times& times, const cell_times& baseline) {
    if (baseline.empty()) { return std::nullopt; }
    // The geometric mean, through logs: every cell weighs the same whether it
    // takes microseconds or seconds.
    double log_sum = 0.0;
    for (const auto& [c, base_time] : baseline) {
        const auto it = times.find(c);
        if (it == times.end() || !(it->second > 0.0) || !std::isfinite(it->second)) { return std::numeric_limits<double>::infinity(); }
        log_sum += std::log(it->second);
    }
    return std::exp(log_sum / static_cast<double>(baseline.size()));
}

std::vector<candidate> table_order(const std::vector<candidate>& measured, const std::vector<std::string>& table) {
    std::vector<candidate> out;
    out.reserve(measured.size());
    std::vector<bool> taken(measured.size(), false);
    const auto take = [&](std::size_t i) {
        out.push_back(measured[i]);
        taken[i] = true;
    };
    for (const auto& word : table) {
        for (std::size_t i = 0; i < measured.size(); ++i) {
            if (!taken[i] && !measured[i].baseline && measured[i].name == word) { take(i); }
        }
    }
    for (std::size_t i = 0; i < measured.size(); ++i) {
        if (!taken[i] && measured[i].baseline) { take(i); }
    }
    for (std::size_t i = 0; i < measured.size(); ++i) {
        if (!taken[i]) { take(i); }
    }
    return out;
}

void apply_margin_rule(std::vector<candidate>& list, double margin) {
    // `later` beats `earlier` by the margin when it is that much faster. An
    // infinite score never beats anything, and two infinite scores tie.
    const auto beats = [margin](const candidate& later, const candidate& earlier) {
        return std::isfinite(later.score) && later.score * (1.0 + margin) <= earlier.score;
    };
    for (bool swapped = true; swapped;) {
        swapped = false;
        for (std::size_t i = 1; i < list.size(); ++i) {
            if (beats(list[i], list[i - 1])) {
                std::swap(list[i], list[i - 1]);
                swapped = true;
            }
        }
    }
}

ranking rank(const std::vector<candidate>& measured, const std::vector<std::string>& table, double margin) {
    ranking r;
    r.order = table_order(measured, table);
    apply_margin_rule(r.order, margin);
    bool below = false;
    for (const auto& c : r.order) {
        if (c.baseline) {
            below = true;
        } else {
            (below ? r.dropped : r.kept).push_back(c.name);
        }
    }
    return r;
}

namespace {

/** @brief The two keys written for one width. */
std::pair<std::string, std::string> keys_for(const std::string& width) {
    return {"dense." + width + ".provider", "dense." + width + ".auto_order"};
}

/** @brief Whether spec text names `auto` (bare, or with keys after a comma). */
bool says_auto(std::string_view spec) { return spec == "auto" || spec.starts_with("auto,"); }

} // namespace

std::string config_lines(const std::vector<width_order>& orders) {
    std::string out;
    for (const auto& o : orders) {
        const auto [provider_key, order_key] = keys_for(o.width);
        out += provider_key + " = \"auto\"\n";
        out += order_key + " = [";
        for (std::size_t i = 0; i < o.words.size(); ++i) {
            out += (i == 0 ? "\"" : ", \"") + o.words[i] + "\"";
        }
        out += "]\n";
    }
    return out;
}

expected<std::string, std::string> rewrite_config(std::string_view text, const std::vector<width_order>& orders) {
    toml::document doc;
    if (const auto err = toml::parse(text, doc); !err) {
        return unexpected(std::string("line ") + std::to_string(err.line) + ": " + toml::to_string(err.code) + ": " + err.message);
    }
    std::vector<toml::replacement> reps;
    for (const auto& o : orders) {
        const auto [provider_key, order_key] = keys_for(o.width);
        const toml::entry* existing = doc.find(provider_key);
        if (existing == nullptr || existing->val.type != toml::kind::string || !says_auto(existing->val.text)) {
            reps.push_back({.key = provider_key, .val = toml::value::from_string("auto")});
        }
        reps.push_back({.key = order_key, .val = toml::value::from_array(o.words)});
    }
    std::string out;
    if (const auto err = toml::rewrite(text, std::span<const toml::replacement>(reps), out); !err) {
        return unexpected(std::string("line ") + std::to_string(err.line) + ": " + toml::to_string(err.code) + ": " + err.message);
    }
    return out;
}

} // namespace blasius::bench
