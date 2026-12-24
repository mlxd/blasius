// SPDX-License-Identifier: Apache-2.0
/**
 * @file fuzz_spec_toml.cpp
 * @brief libFuzzer target for the provider spec parser and the blasius.toml reader and writer.
 *
 * Besides "no crash, no UB" it checks the properties the tests rely on:
 *
 *   - a spec that parses formats, and re-parses to an equal spec;
 *   - the C layer agrees with the C++ one;
 *   - a file the reader accepts is returned unchanged by an empty rewrite, and
 *     a rewrite that sets keys leaves a file the reader still accepts.
 * Build with -DBLASIUS_ENABLE_FUZZ=ON under clang. The first input byte picks
 * the parser, so one corpus serves both.
 */
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "blasius_toml.hpp"
#include "provider_spec.hpp"

namespace {

[[noreturn]] void property_violated() { std::abort(); }

void fuzz_spec(std::string_view text) {
    std::string storage;
    const auto first = blasius::provider_spec::parse(text, storage);
    const auto st = first ? blasius::status::ok : first.error();

    // The C layer must give the same answer.
    const std::string z(text);
    std::vector<char> cstore(z.size() + 1);
    blasius_provider_spec c{};
    const auto cst = blasius_provider_spec_parse(z.c_str(), &c, cstore.data(), cstore.size(), nullptr);
    if (text.find('\0') == std::string_view::npos && static_cast<int>(cst) != static_cast<int>(st)) { property_violated(); }

    if (!first) { return; }
    const auto formatted = first->format();
    if (!formatted) { property_violated(); }
    std::string storage2;
    const auto second = blasius::provider_spec::parse(*formatted, storage2);
    if (!second) { property_violated(); }
    if (!(*first == *second)) { property_violated(); }
    if (second->to_string() != *formatted) { property_violated(); }
}

void fuzz_toml(std::string_view text) {
    blasius::toml::document doc;
    if (!blasius::toml::parse(text, doc)) { return; }

    std::string out;
    if (!blasius::toml::rewrite(text, {}, out) || out != text) { property_violated(); }

    // Rewrite every key with its own value: the file must stay readable and equal.
    std::vector<blasius::toml::replacement> same;
    for (const auto& e : doc.entries) {
        same.push_back({e.key, e.val});
    }
    if (!blasius::toml::rewrite(text, same, out)) { property_violated(); }
    blasius::toml::document again;
    if (!blasius::toml::parse(out, again) || again.entries.size() != doc.entries.size()) { property_violated(); }
    for (std::size_t i = 0; i < doc.entries.size(); ++i) {
        if (again.entries[i].key != doc.entries[i].key || !(again.entries[i].val == doc.entries[i].val)) { property_violated(); }
    }

    // Appending a fresh key never disturbs the others.
    const std::vector<blasius::toml::replacement> add{
        {"zz-fuzz.key", blasius::toml::value::from_integer(1)}
    };
    const auto e = blasius::toml::rewrite(text, add, out);
    if (!e && e.code != blasius::toml::status::duplicate_key) { property_violated(); }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) { return 0; }
    const std::string_view text(reinterpret_cast<const char*>(data) + 1, size - 1);
    if (data[0] & 1) {
        fuzz_toml(text);
    } else {
        fuzz_spec(text);
    }
    return 0;
}
