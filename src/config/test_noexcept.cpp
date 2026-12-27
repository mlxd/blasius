// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_noexcept.cpp
 * @brief Built with -fno-exceptions together with the sources under test: proves the text layer
 *        needs no exception support.
 */
#include <iostream>
#include <string>

#include "blasius_toml.hpp"
#include "provider_spec.hpp"

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::cerr << __FILE__ << ':' << __LINE__ << ": check failed: " #cond "\n"; \
            return 1;                                                                  \
        }                                                                              \
    } while (0)

int main() {
    std::string storage;
    const auto spec = blasius::provider_spec::parse("mkl,threading=serial", storage);
    CHECK(spec.has_value());
    CHECK(spec->to_string() == "mkl,threading=serial");
    const auto bogus = blasius::provider_spec::parse("mkl,bogus=1", storage);
    CHECK(!bogus.has_value());
    CHECK(bogus.error() == blasius::status::unknown_key);

    blasius::toml::document doc;
    CHECK(blasius::toml::parse("a.b = \"x\" # c\nn = 3\n", doc));
    CHECK(doc.entries.size() == 2);
    CHECK(blasius::toml::parse("[t]\n", doc).code == blasius::toml::status::unsupported);

    std::string out;
    const blasius::toml::replacement r{.key = "n", .val = blasius::toml::value::from_integer(4)};
    CHECK(blasius::toml::rewrite("a.b = \"x\" # c\nn = 3\n", {&r, 1}, out));
    CHECK(out == "a.b = \"x\" # c\nn = 4\n");
    return 0;
}
