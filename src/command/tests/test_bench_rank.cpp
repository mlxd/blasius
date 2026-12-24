// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_bench_rank.cpp
 * @brief Unit tests of blasius bench's ranking and config lines
 *        (bench_rank.hpp): the geometric-mean score, the 5%
 *        rule with table order on ties, dropping below the Baseline provider,
 *        and the line-preserving rewrite of blasius.toml.
 */
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "bench_rank.hpp"

using namespace blasius::bench;
using strings = std::vector<std::string>;

namespace {

/** @brief The names of a ranking's full order. */
strings names(const ranking& r) {
    strings out;
    for (const auto& c : r.order) {
        out.push_back(c.name);
    }
    return out;
}

/** @brief A measured provider. */
candidate prov(const char* name, double s) { return {.name = name, .baseline = false, .score = s}; }

/** @brief The Baseline provider. */
candidate base(double s) { return {.name = "shipped-baseline", .baseline = true, .score = s}; }

constexpr double kInf = std::numeric_limits<double>::infinity();

/** @brief A cell: `routine` at order `n`. */
cell at(const char* routine, long n) { return {.routine = routine, .size = n}; }

} // namespace

TEST_CASE("score is the geometric mean over the Baseline provider's cells", "[bench]") {
    const cell_times baseline = {
        {at("dgemm",  64), 1.0},
        {at("dgetrf", 64), 4.0},
    };
    const cell_times t = {
        {at("dgemm",  64),  2.0  },
        {at("dgetrf", 64),  8.0  },
        {at("dgemm",  256), 100.0},
    };
    CHECK_THAT(score(baseline, baseline).value_or(-1.0), Catch::Matchers::WithinRel(2.0, 1e-12));
    // The extra 256 cell is not one of the Baseline provider's, so it does not count.
    CHECK_THAT(score(t, baseline).value_or(-1.0), Catch::Matchers::WithinRel(4.0, 1e-12));
    // A provider that missed one of the Baseline provider's cells can't finish the workload.
    const cell_times partial = {
        {at("dgemm", 64), 0.5},
    };
    CHECK(std::isinf(score(partial, baseline).value_or(-1.0)));
    CHECK_FALSE(score(t, {}).has_value());
}

TEST_CASE("a provider must beat the one before it by 5% to outrank it", "[bench]") {
    const strings table = {"aocl", "mkl"};
    SECTION("20% faster: mkl outranks aocl despite the table") {
        const auto r = rank({base(10.0), prov("mkl", 5.0), prov("aocl", 6.0)}, table);
        CHECK(names(r) == strings{"mkl", "aocl", "shipped-baseline"});
        CHECK(r.kept == strings{"mkl", "aocl"});
    }
    SECTION("2% faster is a tie: the table order holds") {
        const auto r = rank({base(10.0), prov("mkl", 5.0), prov("aocl", 5.1)}, table);
        CHECK(r.kept == strings{"aocl", "mkl"});
    }
    SECTION("exactly 5% faster outranks") {
        const auto r = rank({base(10.0), prov("mkl", 1.0), prov("aocl", 1.05)}, table);
        CHECK(r.kept == strings{"mkl", "aocl"});
    }
    SECTION("the rule also moves a provider past several") {
        const auto r = rank({base(10.0), prov("openblas", 1.0), prov("mkl", 5.0), prov("aocl", 6.0)}, table);
        CHECK(r.kept == strings{"openblas", "mkl", "aocl"});
    }
}

TEST_CASE("providers ranked below the Baseline provider are dropped", "[bench]") {
    const strings table = {"aocl", "mkl"};
    SECTION("a table word clearly slower than the Baseline provider") {
        const auto r = rank({base(10.0), prov("mkl", 5.0), prov("aocl", 15.0)}, table);
        CHECK(r.kept == strings{"mkl"});
        CHECK(r.dropped == strings{"aocl"});
    }
    SECTION("a table word within 5% of the Baseline provider keeps its table place") {
        const auto r = rank({base(10.0), prov("mkl", 10.3)}, table);
        CHECK(r.kept == strings{"mkl"});
    }
    SECTION("a word outside the table must beat the Baseline provider by 5% to earn a place") {
        CHECK(rank({base(10.0), prov("openblas", 9.8)}, table).dropped == strings{"openblas"});
        CHECK(rank({base(10.0), prov("openblas", 9.0)}, table).kept == strings{"openblas"});
    }
    SECTION("a provider that could not finish the workload ranks last") {
        const auto r = rank({base(10.0), prov("mkl", kInf), prov("aocl", 5.0)}, table);
        CHECK(r.kept == strings{"aocl"});
        CHECK(r.dropped == strings{"mkl"});
    }
    SECTION("nothing faster leaves an empty order") {
        const auto r = rank({base(1.0), prov("netlib", 50.0)}, table);
        CHECK(r.kept.empty());
        CHECK(r.dropped == strings{"netlib"});
    }
}

TEST_CASE("table order: table words, then the Baseline provider, then the rest in preset order", "[bench]") {
    const auto order =
        table_order({base(1.0), prov("openblas", 1.0), prov("netlib", 1.0), prov("mkl", 1.0), prov("aocl", 1.0)}, {"aocl", "mkl"});
    strings got;
    for (const auto& c : order) {
        got.push_back(c.name);
    }
    CHECK(got == strings{"aocl", "mkl", "shipped-baseline", "openblas", "netlib"});
    // Equal scores change nothing.
    auto copy = order;
    apply_margin_rule(copy);
    for (std::size_t i = 0; i < copy.size(); ++i) {
        CHECK(copy[i].name == order[i].name);
    }
}

TEST_CASE("config lines set provider = auto and the ranked auto_order per width", "[bench]") {
    const std::vector<width_order> orders = {
        {.width = "lp64",  .words = {"mkl", "openblas"}},
        {.width = "ilp64", .words = {}                 },
    };
    CHECK(config_lines(orders) ==
          "dense.lp64.provider = \"auto\"\n"
          "dense.lp64.auto_order = [\"mkl\", \"openblas\"]\n"
          "dense.ilp64.provider = \"auto\"\n"
          "dense.ilp64.auto_order = []\n");
}

TEST_CASE("rewrite_config replaces only the provider and auto_order lines", "[bench]") {
    const std::vector<width_order> orders = {
        {.width = "lp64",  .words = {"mkl"}            },
        {.width = "ilp64", .words = {"mkl", "openblas"}},
    };
    const std::vector<width_order> lp64_mkl = {
        {.width = "lp64", .words = {"mkl"}},
    };
    SECTION("other lines and comments keep their bytes; missing keys are appended") {
        const std::string before = "# my config\n"
                                   "threads = 4   # pinned\n"
                                   "dense.lp64.provider   =  'openblas'  # was this\n"
                                   "\n"
                                   "sparse.provider = \"reference\"\n"
                                   "dense.lp64.auto_order = [\"x\"]\n";
        const auto after = rewrite_config(before, orders);
        REQUIRE(after.has_value());
        CHECK(*after ==
              "# my config\n"
              "threads = 4   # pinned\n"
              "dense.lp64.provider   =  \"auto\"  # was this\n"
              "\n"
              "sparse.provider = \"reference\"\n"
              "dense.lp64.auto_order = [\"mkl\"]\n"
              "dense.ilp64.provider = \"auto\"\n"
              "dense.ilp64.auto_order = [\"mkl\", \"openblas\"]\n");
    }
    SECTION("a provider line that already says auto, with keys, keeps them") {
        const auto after = rewrite_config("dense.lp64.provider = \"auto,threading=serial\"\n", lp64_mkl);
        REQUIRE(after.has_value());
        CHECK(*after == "dense.lp64.provider = \"auto,threading=serial\"\ndense.lp64.auto_order = [\"mkl\"]\n");
    }
    SECTION("an empty file gets the lines") {
        const auto after = rewrite_config("", lp64_mkl);
        REQUIRE(after.has_value());
        CHECK(*after == "dense.lp64.provider = \"auto\"\ndense.lp64.auto_order = [\"mkl\"]\n");
    }
    SECTION("text the writer can't edit is refused, not guessed at") {
        CHECK_FALSE(rewrite_config("[dense]\nprovider = \"mkl\"\n", orders).has_value());
        CHECK_FALSE(rewrite_config("not toml at all\n", orders).has_value());
    }
}
