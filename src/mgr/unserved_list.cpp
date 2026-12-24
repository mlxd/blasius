// SPDX-License-Identifier: Apache-2.0
/**
 * @file unserved_list.cpp
 * @brief Build-time generator of docs/FAILURES.md's list of the routines the Shipped baseline
 *        cannot serve.
 *
 *     blasius_unserved_list <output.md> <platform>
 *
 * For each width, the Shipped baseline is made the Active provider and its own Baseline provider,
 * so the coverage report's Gaps are exactly the routines it does not export: the Unserved routines
 * of a default configuration. The list is read from the library's exports, never written by hand,
 * and the build writes it to `<output.md>` as the Markdown block FAILURES.md carries for `<platform>`
 * (cmake/BlasiusUnservedList.cmake compares the two).
 *
 * The environment and `blasius.toml` are not consulted: the provider and its Baseline provider are
 * both set here, so a developer's BLASIUS_DENSE_* settings cannot change the list.
 */
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "dispatch_table.hpp"
#include "registry.hpp"

namespace {

using blasius::config::IndexWidth;

/** @brief The Baseline provider for the run: the Shipped baseline itself. */
std::vector<blasius::config::ProviderConfig> shippedOnly(IndexWidth width) { return blasius::providers::baselineCandidates(width); }

/** @brief The routines the Shipped baseline of `width` does not export, in table order; empty on failure. */
bool unservedAt(IndexWidth width, std::vector<std::string>& out) {
    blasius::DispatchTable table;
    table.setBaselineSource(&shippedOnly);
    const auto candidates = shippedOnly(width);
    if (candidates.empty() || !table.swap(candidates.front()).has_value()) { return false; }
    for (auto& gap : table.coverage(width).gaps) {
        if (gap.route == blasius::Route::Unserved) { out.push_back(std::move(gap.routine)); }
    }
    return true;
}

/** @brief One list as Markdown: each routine in code spans, comma-separated. */
std::string codeList(const std::vector<std::string>& names) {
    std::string text;
    for (const auto& name : names) {
        text += (text.empty() ? "`" : ", `") + name + "`";
    }
    return text.empty() ? std::string{"none"} : text;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: blasius_unserved_list <output.md> <platform>\n";
        return 2;
    }
    const std::string platform = argv[2];
    std::vector<std::string> lp64;
    std::vector<std::string> ilp64;
    if (!unservedAt(IndexWidth::LP64, lp64) || !unservedAt(IndexWidth::ILP64, ilp64)) {
        std::cerr << "blasius_unserved_list: the Shipped baseline could not be loaded\n";
        return 1;
    }

    std::string block = "- **" + platform + "**";
    if (lp64 == ilp64) {
        block += ", both widths (" + std::to_string(lp64.size()) + "): " + codeList(lp64) + "\n";
    } else {
        block += ":\n  - LP64 (" + std::to_string(lp64.size()) + "): " + codeList(lp64) + "\n";
        block += "  - ILP64 (" + std::to_string(ilp64.size()) + "): " + codeList(ilp64) + "\n";
    }
    std::ofstream out(argv[1], std::ios::binary | std::ios::trunc);
    out << block;
    return out ? 0 : 1;
}
