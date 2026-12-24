// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_blasius_toml.cpp
 * @brief Tests of the blasius.toml reader and writer (blasius_toml.hpp):
 *        values, escapes, status lines, and edits that leave every other byte
 *        alone.
 */
#include <catch2/catch_test_macros.hpp>
#include <sstream>
#include <string>
#include <vector>

#include "blasius_toml.hpp"

using namespace blasius::toml;

namespace {

std::vector<std::string> split_lines(const std::string& s) {
    std::vector<std::string> lines;
    std::string cur;
    std::istringstream in(s);
    while (std::getline(in, cur)) {
        lines.push_back(cur);
    }
    return lines;
}

const char* const realistic = R"(# blasius.toml: site policy
dense.provider = "mkl,threading=serial"   # chosen by the site
dense.lp64.auto_order = ["mkl", "openblas"]  # per-width order

# process-wide
threads = 8
load = "eager"
	sparse.all.provider = 'reference'
)";

} // namespace

TEST_CASE("reader: values, lines and offsets", "[toml]") {
    document doc;
    REQUIRE(parse(realistic, doc));
    REQUIRE(doc.entries.size() == 5);

    const entry* provider = doc.find("dense.provider");
    REQUIRE(provider != nullptr);
    REQUIRE(provider->val.type == kind::string);
    REQUIRE(provider->val.text == "mkl,threading=serial");
    REQUIRE(provider->line == 2);
    REQUIRE(std::string(realistic).substr(provider->value_begin, provider->value_end - provider->value_begin) ==
            "\"mkl,threading=serial\"");

    const entry* order = doc.find("dense.lp64.auto_order");
    REQUIRE(order != nullptr);
    REQUIRE(order->val.type == kind::string_array);
    REQUIRE(order->val.items == std::vector<std::string>{"mkl", "openblas"});

    REQUIRE(doc.find("threads")->val.type == kind::integer);
    REQUIRE(doc.find("threads")->val.number == 8);
    REQUIRE(doc.find("sparse.all.provider")->val.text == "reference"); // indented, literal string
    REQUIRE(doc.find("sparse.all.provider")->line == 8);
    REQUIRE(doc.find("nope") == nullptr);
}

TEST_CASE("reader: escapes decode", "[toml]") {
    document doc;
    REQUIRE(parse(R"(a = "q\"b\\t\tn\nuéU\U0001F600")", doc));
    REQUIRE(doc.entries[0].val.text == "q\"b\\t\tn\nu\xc3\xa9U\xf0\x9f\x98\x80");
}

TEST_CASE("reader: statuses are specific and carry a line", "[toml]") {
    document doc;
    SECTION("unsupported") {
        const auto e = parse("a = 1\n[table]\n", doc);
        REQUIRE(e.code == status::unsupported);
        REQUIRE(e.line == 2);
        REQUIRE(doc.entries.empty());
    }
    SECTION("syntax error") {
        const auto e = parse("a = 1\nb = \n", doc);
        REQUIRE(e.code == status::syntax_error);
        REQUIRE(e.line == 2);
    }
    SECTION("duplicate key") {
        const auto e = parse("a = 1\nb = 2\na = 3\n", doc);
        REQUIRE(e.code == status::duplicate_key);
        REQUIRE(e.line == 3);
    }
    SECTION("empty input is an empty document") {
        REQUIRE(parse("", doc));
        REQUIRE(doc.entries.empty());
    }
}

TEST_CASE("writer: replacing two keys leaves every other byte alone", "[toml][writer]") {
    const std::string in = realistic;
    std::vector<replacement> repl{
        {.key = "dense.provider",        .val = value::from_string("auto")                  },
        {.key = "dense.lp64.auto_order", .val = value::from_array({"openblas", "reference"})},
    };
    std::string out;
    REQUIRE(rewrite(in, repl, out));

    const auto a = split_lines(in);
    const auto b = split_lines(out);
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        INFO("line " << i + 1);
        if (i == 1) {
            // key spelling, spacing and the trailing comment stay; only the value changes
            REQUIRE(b[i] == "dense.provider = \"auto\"   # chosen by the site");
        } else if (i == 2) {
            REQUIRE(b[i] == "dense.lp64.auto_order = [\"openblas\", \"reference\"]  # per-width order");
        } else {
            REQUIRE(b[i] == a[i]);
        }
    }

    document doc;
    REQUIRE(parse(out, doc));
    REQUIRE(doc.find("dense.provider")->val.text == "auto");
    REQUIRE(doc.find("dense.lp64.auto_order")->val.items == std::vector<std::string>{"openblas", "reference"});
    REQUIRE(doc.find("threads")->val.number == 8);
}

TEST_CASE("writer: no replacements is the identity", "[toml][writer]") {
    std::string out;
    REQUIRE(rewrite(realistic, {}, out));
    REQUIRE(out == realistic);
}

TEST_CASE("writer: absent keys are appended", "[toml][writer]") {
    std::string out;
    SECTION("after a file ending in a newline") {
        REQUIRE(rewrite("a = 1\n",
                        std::vector<replacement>{
                            {"b.c", value::from_integer(-3)}
        },
                        out));
        REQUIRE(out == "a = 1\nb.c = -3\n");
    }
    SECTION("after a file with no final newline") {
        REQUIRE(rewrite("a = 1 # x",
                        std::vector<replacement>{
                            {"b", value::from_string("y")}
        },
                        out));
        REQUIRE(out == "a = 1 # x\nb = \"y\"\n");
    }
    SECTION("into an empty file") {
        REQUIRE(rewrite("",
                        std::vector<replacement>{
                            {"b", value::from_array({})}
        },
                        out));
        REQUIRE(out == "b = []\n");
    }
    SECTION("using the file's CRLF line ending") {
        REQUIRE(rewrite("a = 1\r\n# c\r\n",
                        std::vector<replacement>{
                            {"b", value::from_integer(2)}
        },
                        out));
        REQUIRE(out == "a = 1\r\n# c\r\nb = 2\r\n");
    }
    SECTION("replace and append together") {
        REQUIRE(rewrite("a = 1\n",
                        std::vector<replacement>{
                            {"b", value::from_integer(2)},
                            {"a", value::from_integer(9)}
        },
                        out));
        REQUIRE(out == "a = 9\nb = 2\n");
    }
}

TEST_CASE("writer: strings are encoded so they read back", "[toml][writer]") {
    const std::string nasty = "quote\" back\\ nl\n tab\t ctl\x01 del\x7f utf8 \xc3\xa9";
    std::string out;
    REQUIRE(rewrite("k = \"old\"\n",
                    std::vector<replacement>{
                        {"k", value::from_string(nasty)}
    },
                    out));
    document doc;
    REQUIRE(parse(out, doc));
    REQUIRE(doc.entries.size() == 1);
    REQUIRE(doc.entries[0].val.text == nasty);
}

TEST_CASE("writer: refuses rather than damage the file", "[toml][writer]") {
    std::string out = "stale";

    SECTION("input the reader rejects") {
        REQUIRE(rewrite("[t]\n",
                        std::vector<replacement>{
                            {"a", value::from_integer(1)}
        },
                        out)
                    .code == status::unsupported);
        REQUIRE(out.empty());
    }
    SECTION("a new key that clashes with an existing one") {
        REQUIRE(rewrite("a = 1\n",
                        std::vector<replacement>{
                            {"a.b", value::from_integer(1)}
        },
                        out)
                    .code == status::duplicate_key);
        REQUIRE(out.empty());
    }
    SECTION("keys that can not be written") {
        for (const char* bad : {"", "a b", "a..b", ".a", "a.", "\"q\"", "a=b"}) {
            INFO("key: " << bad);
            REQUIRE(rewrite("",
                            std::vector<replacement>{
                                {bad, value::from_integer(1)}
            },
                            out)
                        .code == status::bad_argument);
        }
    }
    SECTION("a value that is not UTF-8") {
        REQUIRE(rewrite("",
                        std::vector<replacement>{
                            {"a", value::from_string("\xff")}
        },
                        out)
                    .code == status::bad_argument);
    }
    SECTION("the same key twice") {
        REQUIRE(rewrite("a = 1\n",
                        std::vector<replacement>{
                            {"a", value::from_integer(2)},
                            {"a", value::from_integer(3)}
        },
                        out)
                    .code == status::duplicate_key);
    }
}
