// SPDX-License-Identifier: Apache-2.0
/**
 * @file info_probe.cpp
 * @brief A program that uses one Slot and prints what BLASius says about it, for `info.*` to
 *        compare with `blasius info`.
 *
 * `info_probe <slot key>` makes the Slot's first use, then prints `blasius_get_slot_info`'s
 * provider name and library path, and `blasius_explain`'s value and origin for the Slot's
 * `provider`, one per line. An absent string is an empty line.
 */
#include <iostream>
#include <string_view>

#include "blasius/blasius.hpp"

int main(int argc, char** argv) {
    const std::string_view key = argc == 2 ? argv[1] : "";
    const bool ilp64 = key.ends_with(".ilp64");
    const auto width = ilp64 ? blasius::width::ilp64 : blasius::width::lp64;
    blasius::slot slot = ilp64 ? blasius::dense_ilp64 : blasius::dense_lp64;
    if (key.starts_with("sparse.")) {
        slot = ilp64 ? blasius::sparse_ilp64 : blasius::sparse_lp64;
        (void)blasius::sparse_provider_name(width);
    } else {
        (void)blasius::lookup("cblas_dgemm", width);
    }
    const auto info = blasius::get_slot_info(slot);
    const auto from = blasius::explain(blasius::field::provider, slot);
    if (!info || !from) { return 1; }
    std::cout << info->provider_name.value_or("") << '\n'
              << info->library_path.value_or("") << '\n'
              << from->value.value_or("") << '\n'
              << from->origin.value_or("") << '\n';
    return 0;
}
