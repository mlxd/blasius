// SPDX-License-Identifier: Apache-2.0
/**
 * @file toml_dump.cpp
 * @brief Test helper: reads each file named on the command line with the blasius.toml reader and
 *        prints one JSON object per file, for the tomllib differential test.
 */
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "blasius_toml.hpp"

namespace {

/** @brief Append a string as a JSON string literal. */
void json_string(std::string& out, const std::string& s) {
    out += '"';
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (ch == '"') {
            out += "\\\"";
        } else if (ch == '\\') {
            out += "\\\\";
        } else if (c < 0x20) {
            char buf[8];
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): a fixed-width escape into a stack buffer
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            out += buf;
        } else {
            out += ch;
        }
    }
    out += '"';
}

} // namespace

/** @brief Parse the file named on the command line and print it as JSON (for the differential test). */
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        std::ifstream in(argv[i], std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

        blasius::toml::document doc;
        const auto err = blasius::toml::parse(text, doc);

        std::string json = "{\"status\":";
        json_string(json, blasius::toml::to_string(err.code));
        json += ",\"line\":" + std::to_string(err.line) + ",\"message\":";
        json_string(json, err.message);
        json += ",\"entries\":{";
        bool first = true;
        for (const auto& e : doc.entries) {
            if (!first) { json += ','; }
            first = false;
            json_string(json, e.key);
            json += ':';
            switch (e.val.type) {
                case blasius::toml::kind::string: json_string(json, e.val.text); break;
                case blasius::toml::kind::integer: json += std::to_string(e.val.number); break;
                case blasius::toml::kind::string_array: {
                    json += '[';
                    for (std::size_t k = 0; k < e.val.items.size(); ++k) {
                        if (k > 0) { json += ','; }
                        json_string(json, e.val.items[k]);
                    }
                    json += ']';
                    break;
                }
            }
        }
        json += "}}\n";
        std::fputs(json.c_str(), stdout);
    }
    return 0;
}
