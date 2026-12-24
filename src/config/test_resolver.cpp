// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_resolver.cpp
 * @brief Tests for the configuration resolver.
 */
// NOLINTBEGIN(bugprone-unchecked-optional-access): test assertions dereference the optional under test; the check does not model Catch2's REQUIRE
// NOLINTBEGIN(concurrency-mt-unsafe): the test sets and reads the process environment on the Catch2 thread, before the code under test reads it
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

#include "resolver.hpp"
#include "resolver_impl.hpp"
#include "shipped_baseline_build.hpp"

using namespace blasius;
using namespace blasius::config;

namespace {

/** @brief A resolver over a fake environment and fake files, with its messages captured. */
struct harness {
    std::map<std::string, std::string> env;
    std::map<std::string, std::string> files;
    std::string libdir = "/fake/prefix/lib";
    std::vector<std::pair<log_level, std::string>> logs;
    std::vector<blasius_log_event> events; /**< logs[i]'s event */
    std::optional<presets::Platform> platform = presets::Platform::LinuxX8664;
    cpu_vendor vendor = cpu_vendor::amd;
    /**
     * -DBLASIUS_AUTO_ORDER as a build would have it: none by default,
     * whatever this build was configured with.
     */
    std::optional<std::string_view> build_order;
    std::optional<std::string_view> config_dir; /**< -DBLASIUS_CONFIG_DIR likewise */
    bool lib_ok = true;
    std::unique_ptr<resolver> r;

    resolver& make() {
        resolver_options o;
        o.getenv_fn = [this](const char* n) -> const char* {
            const auto it = env.find(n);
            return it == env.end() ? nullptr : it->second.c_str();
        };
        o.read_file = [this](const std::string& p, std::string& out) {
            const auto it = files.find(p);
            if (it == files.end()) { return false; }
            out = it->second;
            return true;
        };
        o.library_dir = [this] { return libdir; };
        o.sink = [this](const log_entry& m) {
            logs.emplace_back(m.lv, m.text);
            events.push_back(m.event);
        };
        o.platform = platform;
        o.vendor = vendor;
        o.build_auto_order = build_order;
        o.build_config_dir = config_dir;
        o.lib_key_ok = lib_ok;
        r = std::make_unique<resolver>(std::move(o));
        return *r;
    }

    [[nodiscard]] bool logged(log_level l, std::string_view needle) const {
        return std::ranges::any_of(logs, [&](const auto& m) { return m.first == l && m.second.find(needle) != std::string::npos; });
    }
    [[nodiscard]] bool logged_any(std::string_view needle) const {
        return std::ranges::any_of(logs, [&](const auto& m) { return m.second.find(needle) != std::string::npos; });
    }
};

provider_spec word(std::string_view w) {
    provider_spec s;
    s.name = w;
    return s;
}

std::string stated(const provider_choice& c) { return c.stated.to_string(); }

const caller_info lib_a{.object = "libA.so", .file = {}};
const caller_info lib_b{.object = "libB.so", .file = {}};

} // namespace

// ---------------------------------------------------------------------------

TEST_CASE("precedence across all five tiers", "[resolver][precedence]") {
    // Every combination of the four sources; the highest present one wins and
    // nothing present means Default search.
    for (unsigned mask = 0; mask < 16; ++mask) {
        INFO("sources present: " << mask);
        harness h;
        h.env["BLASIUS_CONFIG"] = "/etc/b.toml";
        if ((mask & 2U) != 0) { h.env["BLASIUS_DENSE_LP64_PROVIDER"] = "openblas"; }
        if ((mask & 4U) != 0) { h.files["/etc/b.toml"] = "dense.lp64.provider = \"netlib\"\n"; }
        auto& r = h.make();
        if ((mask & 1U) != 0) { REQUIRE(r.provider(tier::application, slot::dense_lp64, word("mkl"), lib_a).code == status::ok); }
        if ((mask & 8U) != 0) { REQUIRE(r.provider(tier::consumer_default, slot::dense_lp64, word("aocl"), lib_b).code == status::ok); }

        const slot_config c = r.resolve(surface::dense, width::lp64);
        if ((mask & 1U) != 0) {
            CHECK(c.provider.prov.src == source::application);
            CHECK(stated(c.provider) == "mkl");
            CHECK(c.provider.prov.caller == lib_a);
        } else if ((mask & 2U) != 0) {
            CHECK(c.provider.prov.src == source::env);
            CHECK(stated(c.provider) == "openblas");
            CHECK(c.provider.prov.origin == "BLASIUS_DENSE_LP64_PROVIDER");
        } else if ((mask & 4U) != 0) {
            CHECK(c.provider.prov.src == source::file);
            CHECK(stated(c.provider) == "netlib");
            CHECK(c.provider.prov.origin == "/etc/b.toml:1");
        } else if ((mask & 8U) != 0) {
            CHECK(c.provider.prov.src == source::consumer_default);
            CHECK(stated(c.provider) == "aocl");
            CHECK(c.provider.prov.caller == lib_b);
        } else {
            CHECK(c.provider.prov.src == source::default_search);
            CHECK(c.provider.from_default_search);
            CHECK_FALSE(c.provider.stated.has_identity());
        }
        // Everything that lost is recorded, and only that.
        const int present = __builtin_popcount(mask);
        const int expect_shadowed = present == 0 ? 0 : present - 1;
        CHECK(std::cmp_equal(c.provider.prov.shadowed.size(), expect_shadowed));
        for (const auto& s : c.provider.prov.shadowed) {
            CHECK(s.why == shadowed_request::reason::lower_tier);
        }
    }
}

TEST_CASE("an injected file keeps file rank: env still beats it, a Consumer default does not", "[resolver][precedence]") {
    harness h;
    h.env["BLASIUS_DENSE_LP64_PROVIDER"] = "openblas";
    auto& r = h.make();
    REQUIRE(r.set_config_text("dense.lp64.provider = \"netlib\"\ndense.ilp64.provider = \"mkl\"\n").has_value());
    REQUIRE(r.provider(tier::consumer_default, slot::dense_all, word("aocl"), lib_a).code == status::ok);
    const auto lp = r.resolve(surface::dense, width::lp64);
    const auto il = r.resolve(surface::dense, width::ilp64);
    CHECK(stated(lp.provider) == "openblas");
    CHECK(lp.provider.prov.src == source::env);
    CHECK(stated(il.provider) == "mkl");
    CHECK(il.provider.prov.src == source::file);
    CHECK(il.provider.prov.origin == "<injected>:2");
}

TEST_CASE("provider identity is one unit: an env path never combines with file mangling", "[resolver][identity]") {
    harness h;
    h.env["BLASIUS_CONFIG"] = "/c.toml";
    h.env["BLASIUS_DENSE_LP64_PROVIDER"] = "/opt/lib/libfoo.so";
    h.files["/c.toml"] = "dense.lp64.provider = \"scipy-openblas,prefix=scipy_,suffix=64_,threading=serial\"\n";
    auto& r = h.make();
    const auto c = r.resolve(surface::dense, width::lp64);
    CHECK(stated(c.provider) == "/opt/lib/libfoo.so");
    REQUIRE(c.provider.stated.path.has_value());
    CHECK_FALSE(c.provider.stated.prefix.has_value());
    CHECK_FALSE(c.provider.stated.suffix.has_value());
    CHECK(c.provider.stated.threading == threading::unset);
    CHECK_FALSE(c.provider.preset.has_value());
    // The file's identity is recorded as shadowed, whole.
    REQUIRE(c.provider.prov.shadowed.size() == 1);
    CHECK(c.provider.prov.shadowed[0].src == source::file);
    CHECK(c.provider.prov.shadowed[0].value == "scipy-openblas,prefix=scipy_,suffix=64_,threading=serial");
}

TEST_CASE("fortran_returns comes from env and blasius.toml, a word's preset fills it, a bad value is rejected", "[resolver][identity]") {
    harness h;
    SECTION("env") {
        h.env["BLASIUS_DENSE_LP64_PROVIDER"] = "/opt/lib/libg77lapack.so,fortran_returns=f2c";
        auto& r = h.make();
        const auto c = r.resolve(surface::dense, width::lp64);
        CHECK(c.provider.prov.src == source::env);
        CHECK(c.provider.stated.fortran_returns == fortran_returns::f2c);
        CHECK(c.provider.effective.fortran_returns == fortran_returns::f2c);
        CHECK(stated(c.provider) == "/opt/lib/libg77lapack.so,fortran_returns=f2c");
    }
    SECTION("blasius.toml") {
        h.env["BLASIUS_CONFIG"] = "/c.toml";
        h.files["/c.toml"] = "dense.ilp64.provider = \"/opt/lib/libifl.so,suffix=64_,fortran_returns=intel\"\n";
        auto& r = h.make();
        const auto c = r.resolve(surface::dense, width::ilp64);
        CHECK(c.provider.prov.src == source::file);
        CHECK(c.provider.stated.fortran_returns == fortran_returns::intel);
        CHECK(c.provider.effective.to_string() == "/opt/lib/libifl.so,suffix=64_,fortran_returns=intel");
    }
    SECTION("the mkl preset states intel, as libmkl_rt's default interface layer returns COMPLEX; a stated value wins") {
        auto& r = h.make();
        REQUIRE(r.provider(tier::application, slot::dense_lp64, word("mkl"), lib_a).code == status::ok);
        provider_spec gnu = word("mkl"); // MKL_INTERFACE_LAYER=GNU
        gnu.fortran_returns = fortran_returns::gnu;
        REQUIRE(r.provider(tier::application, slot::dense_ilp64, gnu, lib_a).code == status::ok);
        CHECK(r.resolve(surface::dense, width::lp64).provider.effective.fortran_returns == fortran_returns::intel);
        CHECK(r.resolve(surface::dense, width::ilp64).provider.effective.fortran_returns == fortran_returns::gnu);
    }
    SECTION("the openblas preset states gnu; a stated value wins over it") {
        auto& r = h.make();
        REQUIRE(r.provider(tier::application, slot::dense_lp64, word("openblas"), lib_a).code == status::ok);
        provider_spec f2c = word("openblas");
        f2c.fortran_returns = fortran_returns::f2c;
        REQUIRE(r.provider(tier::application, slot::dense_ilp64, f2c, lib_a).code == status::ok);
        const auto lp = r.resolve(surface::dense, width::lp64);
        CHECK(lp.provider.stated.fortran_returns == fortran_returns::unset);
        CHECK(lp.provider.effective.fortran_returns == fortran_returns::gnu);
        CHECK(r.resolve(surface::dense, width::ilp64).provider.effective.fortran_returns == fortran_returns::f2c);
    }
    SECTION("a bad value drops the entry with a Warning") {
        h.env["BLASIUS_DENSE_LP64_PROVIDER"] = "mkl,fortran_returns=g77";
        auto& r = h.make();
        const auto c = r.resolve(surface::dense, width::lp64);
        CHECK(c.provider.prov.src != source::env);
        CHECK(h.logged(log_level::warning, "BLASIUS_DENSE_LP64_PROVIDER"));
    }
}

TEST_CASE("cblas comes from env and blasius.toml, a word's preset fills native, a bad value is rejected", "[resolver][identity]") {
    harness h;
    SECTION("env") {
        h.env["BLASIUS_DENSE_LP64_PROVIDER"] = "/opt/lib/libfortranblas.so,cblas=adapter";
        auto& r = h.make();
        const auto c = r.resolve(surface::dense, width::lp64);
        CHECK(c.provider.prov.src == source::env);
        CHECK(c.provider.stated.cblas == cblas::adapter);
        CHECK(c.provider.effective.cblas == cblas::adapter);
        CHECK(stated(c.provider) == "/opt/lib/libfortranblas.so,cblas=adapter");
    }
    SECTION("blasius.toml") {
        h.env["BLASIUS_CONFIG"] = "/c.toml";
        h.files["/c.toml"] = "dense.ilp64.provider = \"/opt/lib/libifl.so,suffix=64_,cblas=auto\"\n";
        auto& r = h.make();
        const auto c = r.resolve(surface::dense, width::ilp64);
        CHECK(c.provider.prov.src == source::file);
        CHECK(c.provider.stated.cblas == cblas::auto_);
        CHECK(c.provider.effective.to_string() == "/opt/lib/libifl.so,suffix=64_,cblas=auto");
    }
    SECTION("a preset states native; a stated value wins over it") {
        auto& r = h.make();
        REQUIRE(r.provider(tier::application, slot::dense_lp64, word("openblas"), lib_a).code == status::ok);
        provider_spec adapter = word("openblas");
        adapter.cblas = cblas::adapter;
        REQUIRE(r.provider(tier::application, slot::dense_ilp64, adapter, lib_a).code == status::ok);
        const auto lp = r.resolve(surface::dense, width::lp64);
        CHECK(lp.provider.stated.cblas == cblas::unset);
        CHECK(lp.provider.effective.cblas == cblas::native);
        CHECK(r.resolve(surface::dense, width::ilp64).provider.effective.cblas == cblas::adapter);
    }
    SECTION("a bad value drops the entry with a Warning") {
        h.env["BLASIUS_DENSE_LP64_PROVIDER"] = "mkl,cblas=auto_";
        auto& r = h.make();
        const auto c = r.resolve(surface::dense, width::lp64);
        CHECK(c.provider.prov.src != source::env);
        CHECK(h.logged(log_level::warning, "BLASIUS_DENSE_LP64_PROVIDER"));
    }
}

TEST_CASE("a word fills its preset and explicit fields override it within the source", "[resolver][identity]") {
    harness h;
    auto& r = h.make();
    REQUIRE(r.provider(tier::application, slot::dense_ilp64, word("scipy-openblas"), lib_a).code == status::ok);
    provider_spec custom = word("scipy-openblas");
    custom.prefix = ""; // stated empty: wins over the preset's scipy_
    custom.threading = threading::serial;
    REQUIRE(r.provider(tier::application, slot::dense_lp64, custom, lib_a).code == status::ok);

    const auto il = r.resolve(surface::dense, width::ilp64);
    REQUIRE(il.provider.preset.has_value());
    CHECK(*il.provider.preset == presets::Provider::ScipyOpenblas);
    const auto* art = presets::find_artifact(presets::Provider::ScipyOpenblas, presets::Platform::LinuxX8664, presets::Width::Ilp64,
                                             presets::ArtifactKind::Shared);
    REQUIRE(art != nullptr);
    CHECK(il.provider.effective.prefix.value_or("") == std::string(art->mangling.c_prefix));
    CHECK(il.provider.effective.suffix.value_or("") == std::string(art->mangling.c_suffix));
    CHECK(il.provider.effective.suffix.value_or("") == "64_");
    CHECK_FALSE(il.provider.stated.prefix.has_value()); // as stated

    const auto lp = r.resolve(surface::dense, width::lp64);
    CHECK(lp.provider.effective.prefix.value_or("x").empty());
    CHECK(lp.provider.effective.prefix.has_value());
    CHECK(lp.provider.effective.threading == threading::serial);
}

TEST_CASE("everything else merges per field", "[resolver][merge]") {
    harness h;
    h.env["BLASIUS_THREADS"] = "4";
    h.env["BLASIUS_CONFIG"] = "/c.toml";
    h.files["/c.toml"] = "on_missing = \"abort\"\nthreads = 2\nrow_major = \"fast\"\nlog = \"info\"\n";
    auto& r = h.make();
    REQUIRE(r.nancheck(tier::consumer_default, nancheck::on, lib_a).code == status::ok);
    REQUIRE(r.load(tier::application, load_mode::eager, lib_b).code == status::ok);
    REQUIRE(r.row_major(tier::consumer_default, row_major::exact, lib_a).code == status::ok);
    const auto p = r.resolve_process();
    CHECK(p.threads.value == 4);
    CHECK(p.threads.prov.src == source::env);
    CHECK(p.on_missing.value == on_missing::abort);
    CHECK(p.on_missing.prov.src == source::file);
    CHECK(p.nancheck.value == nancheck::on);
    CHECK(p.nancheck.prov.src == source::consumer_default);
    CHECK(p.row_major.value == row_major::fast); // file beats the Consumer default
    CHECK(p.load.value == load_mode::eager);
    CHECK(p.load.prov.src == source::application);
    CHECK(p.log.value == "info");
    CHECK(p.preload.value == preload_named); // the default
    CHECK(p.preload.prov.src == source::default_search);
    CHECK(p.default_width.value == width::lp64);
    CHECK(p.default_width.prov.src == source::default_search);
    CHECK(p.threads.prov.shadowed.size() == 1); // the file's threads = 2
}

TEST_CASE("sparse.on_missing is a field of its own, and on_missing answers while it is unset", "[resolver][merge][on_missing]") {
    using choice = sparse_on_missing;
    SECTION("every source sets it, with the normal precedence") {
        for (unsigned mask = 0; mask < 16; ++mask) {
            INFO("sources present: " << mask);
            harness h;
            h.env["BLASIUS_CONFIG"] = "/c.toml";
            if ((mask & 2U) != 0) { h.env["BLASIUS_SPARSE_ON_MISSING"] = "abort"; }
            if ((mask & 4U) != 0) { h.files["/c.toml"] = "# a comment\nsparse.on_missing = \"baseline\"\n"; }
            auto& r = h.make();
            if ((mask & 1U) != 0) { REQUIRE(r.sparse_on_missing(tier::application, choice::status, lib_a).code == status::ok); }
            if ((mask & 8U) != 0) { REQUIRE(r.sparse_on_missing(tier::consumer_default, choice::status, lib_b).code == status::ok); }
            const auto p = r.resolve_process();
            const auto& v = p.sparse_on_missing;
            if ((mask & 1U) != 0) {
                CHECK(v.value == choice::status);
                CHECK(v.prov.src == source::application);
                CHECK(v.prov.caller == lib_a);
            } else if ((mask & 2U) != 0) {
                CHECK(v.value == choice::abort);
                CHECK(v.prov.origin == "BLASIUS_SPARSE_ON_MISSING");
            } else if ((mask & 4U) != 0) {
                CHECK(v.value == choice::baseline);
                CHECK(v.prov.origin == "/c.toml:2");
            } else if ((mask & 8U) != 0) {
                CHECK(v.value == choice::status);
                CHECK(v.prov.src == source::consumer_default);
            } else {
                CHECK_FALSE(v.value.has_value());
                CHECK(v.prov.src == source::default_search);
            }
            CHECK(p.sparse_choice() == v.value.value_or(choice::baseline));
        }
    }

    SECTION("unset, it follows on_missing; set, it wins over a higher source of on_missing") {
        harness h;
        h.env["BLASIUS_CONFIG"] = "/c.toml";
        auto& r = h.make();
        REQUIRE(r.on_missing(tier::application, on_missing::abort, lib_a).code == status::ok);
        CHECK(r.process_view().sparse_choice() == choice::abort);
        CHECK(r.report(field::sparse_on_missing, surface::sparse, width::lp64).value == "(unset)");
        REQUIRE(r.sparse_on_missing(tier::consumer_default, choice::baseline, lib_b).code == status::ok);
        CHECK(r.process_view().sparse_choice() == choice::baseline);
        CHECK(r.process_view().on_missing.value == on_missing::abort);
    }

    SECTION("status is a value for sparse alone") {
        harness h;
        h.env["BLASIUS_ON_MISSING"] = "status";
        h.env["BLASIUS_SPARSE_ON_MISSING"] = "status";
        auto& r = h.make();
        const auto p = r.process_view();
        CHECK(p.on_missing.value == on_missing::baseline);
        REQUIRE(p.on_missing.prov.shadowed.size() == 1);
        CHECK(p.on_missing.prov.shadowed[0].why == shadowed_request::reason::rejected);
        CHECK(p.on_missing.prov.shadowed[0].detail == "expected one of: baseline abort");
        CHECK(h.logged(log_level::warning, "BLASIUS_ON_MISSING"));
        CHECK(p.sparse_choice() == choice::status);
        CHECK(r.apply_text(tier::application, "on_missing", "status").code == status::bad_value);
        CHECK(r.apply_text(tier::application, "sparse.on_missing", "nope").code == status::bad_value);
        CHECK(r.apply_text(tier::application, "sparse.on_missing", "abort").code == status::ok);
        CHECK(r.process_view().sparse_choice() == choice::abort);
        CHECK(r.apply_text(tier::application, "dense.on_missing", "abort").code == status::unknown_key);
    }
}

TEST_CASE("fortran.unserved is info unless a source says abort", "[resolver][merge]") {
    using choice = fortran_unserved;
    for (unsigned mask = 0; mask < 16; ++mask) {
        INFO("sources present: " << mask);
        harness h;
        h.env["BLASIUS_CONFIG"] = "/c.toml";
        if ((mask & 2U) != 0) { h.env["BLASIUS_FORTRAN_UNSERVED"] = "info"; }
        if ((mask & 4U) != 0) { h.files["/c.toml"] = "# a comment\nfortran.unserved = \"abort\"\n"; }
        auto& r = h.make();
        if ((mask & 1U) != 0) { REQUIRE(r.fortran_unserved(tier::application, choice::abort, lib_a).code == status::ok); }
        if ((mask & 8U) != 0) { REQUIRE(r.fortran_unserved(tier::consumer_default, choice::abort, lib_b).code == status::ok); }
        const auto p = r.resolve_process();
        const auto& v = p.fortran_unserved;
        if ((mask & 1U) != 0) {
            CHECK(v.value == choice::abort);
            CHECK(v.prov.src == source::application);
            CHECK(v.prov.caller == lib_a);
        } else if ((mask & 2U) != 0) {
            CHECK(v.value == choice::info);
            CHECK(v.prov.origin == "BLASIUS_FORTRAN_UNSERVED");
        } else if ((mask & 4U) != 0) {
            CHECK(v.value == choice::abort);
            CHECK(v.prov.origin == "/c.toml:2");
        } else if ((mask & 8U) != 0) {
            CHECK(v.value == choice::abort);
            CHECK(v.prov.src == source::consumer_default);
        } else {
            CHECK(v.value == choice::info);
            CHECK(v.prov.src == source::default_search);
        }
        CHECK(r.report(field::fortran_unserved, surface::dense, width::lp64).value == to_string(v.value));
    }

    harness h;
    h.env["BLASIUS_FORTRAN_UNSERVED"] = "status";
    auto& r = h.make();
    CHECK(r.process_view().fortran_unserved.value == choice::info);
    CHECK(h.logged(log_level::warning, "BLASIUS_FORTRAN_UNSERVED"));
    CHECK(r.apply_text(tier::application, "fortran.unserved", "baseline").code == status::bad_value);
    CHECK(r.apply_text(tier::application, "fortran.unserved", "abort").code == status::ok);
    CHECK(r.process_view().fortran_unserved.value == choice::abort);
}

TEST_CASE("per-field merge also covers a Slot's baseline and auto_order next to its provider", "[resolver][merge]") {
    harness h;
    h.env["BLASIUS_DENSE_LP64_PROVIDER"] = "auto";
    h.env["BLASIUS_CONFIG"] = "/c.toml";
    h.files["/c.toml"] = "dense.lp64.baseline = \"openblas\"\ndense.lp64.auto_order = [\"mkl\", \"openblas\"]\n";
    auto& r = h.make();
    REQUIRE(r.provider(tier::consumer_default, slot::dense_lp64, word("accelerate"), lib_a).code == status::ok);
    const std::string_view order[] = {"aocl"};
    REQUIRE(r.auto_order(tier::consumer_default, slot::dense_lp64, order, lib_a).code == status::ok);
    const auto c = r.resolve(surface::dense, width::lp64);
    CHECK(c.provider.is_auto);
    CHECK(c.provider.prov.src == source::env);
    CHECK(stated(c.baseline) == "openblas");
    CHECK(c.baseline.prov.src == source::file);
    CHECK(c.auto_order == std::vector<std::string>{"mkl", "openblas"});
    CHECK(c.auto_order_prov.src == source::file);
}

TEST_CASE("unset baseline and auto_order fall back to the built-in defaults", "[resolver][merge]") {
    harness h;
    auto& r = h.make();
    const auto c = r.view(surface::dense, width::lp64);
    CHECK(c.baseline.from_default_search);
    CHECK(stated(c.baseline) == "shipped-baseline");
    CHECK(c.baseline.prov.src == source::default_search);
    CHECK(c.auto_order == std::vector<std::string>{"aocl", "mkl"}); // AMD
    CHECK(c.auto_order_prov.src == source::auto_);
    const auto sp = r.view(surface::sparse, width::lp64);
    CHECK(sp.auto_order.empty());

    // The sparse Surface has a Baseline provider of its own, the same at both widths.
    for (const auto w : {width::lp64, width::ilp64}) {
        CHECK(stated(r.view(surface::dense, w).baseline) == "shipped-baseline");
        const auto sb = r.view(surface::sparse, w).baseline;
        CHECK(sb.from_default_search);
        CHECK(stated(sb) == "reference");
        CHECK(sb.prov.src == source::default_search);
        CHECK_FALSE(sb.preset.has_value());
    }

    h.vendor = cpu_vendor::intel;
    auto& r2 = h.make();
    CHECK(r2.view(surface::dense, width::ilp64).auto_order == std::vector<std::string>{"mkl"});
    h.platform = presets::Platform::MacosArm64;
    auto& r3 = h.make();
    CHECK(r3.view(surface::dense, width::lp64).auto_order == std::vector<std::string>{"accelerate"});
    h.platform = presets::Platform::LinuxAarch64;
    auto& r4 = h.make();
    CHECK(r4.view(surface::dense, width::lp64).auto_order == std::vector<std::string>{"armpl"});
    h.platform = std::nullopt;
    auto& r5 = h.make();
    CHECK(r5.view(surface::dense, width::lp64).auto_order.empty());
}

TEST_CASE("the cpu vendor selects the Intel, AMD or other row of the auto table", "[resolver][auto]") {
    using presets::Platform;
    using V = std::vector<std::string_view>;
    CHECK(default_auto_order(surface::dense, Platform::LinuxX8664, cpu_vendor::intel, std::nullopt) == V{"mkl"});
    CHECK(default_auto_order(surface::dense, Platform::LinuxX8664, cpu_vendor::amd, std::nullopt) == V{"aocl", "mkl"});
    CHECK(default_auto_order(surface::dense, Platform::LinuxX8664, cpu_vendor::other, std::nullopt).empty());
    // The vendor only splits the x86_64 row.
    for (const auto v : {cpu_vendor::intel, cpu_vendor::amd, cpu_vendor::other}) {
        CHECK(default_auto_order(surface::dense, Platform::LinuxAarch64, v, std::nullopt) == V{"armpl"});
        CHECK(default_auto_order(surface::dense, Platform::MacosArm64, v, std::nullopt) == V{"accelerate"});
        CHECK(default_auto_order(surface::sparse, Platform::LinuxX8664, v, std::nullopt).empty());
    }

    // Through the resolver's vendor option.
    harness h;
    for (const auto& [vendor, row] : {
             std::pair{cpu_vendor::intel, std::vector<std::string>{"mkl"}        },
             std::pair{cpu_vendor::amd,   std::vector<std::string>{"aocl", "mkl"}},
             std::pair{cpu_vendor::other, std::vector<std::string>{}             },
    }) {
        h.vendor = vendor;
        auto& r = h.make();
        const auto c = r.view(surface::dense, width::lp64);
        CHECK(c.auto_order == row);
        CHECK(c.auto_order_prov.src == source::auto_);
        CHECK(r.view(surface::dense, width::ilp64).auto_order == row);
    }
}

TEST_CASE("the build order (BLASIUS_AUTO_ORDER) replaces this build's platform row; empty empties it", "[resolver][auto]") {
    using V = std::vector<std::string_view>;
    const auto host = resolver_options::default_platform();
    if (!host) { SKIP("no preset platform for this build"); }
    for (const auto v : {cpu_vendor::intel, cpu_vendor::amd, cpu_vendor::other}) {
        CHECK(default_auto_order(surface::dense, host, v, "openblas,netlib") == V{"openblas", "netlib"});
        CHECK(default_auto_order(surface::dense, host, v, "").empty());
        CHECK(default_auto_order(surface::sparse, host, v, "openblas").empty()); // dense only
    }
    // Another platform's row is not this build's to replace.
    const auto other = *host == presets::Platform::MacosArm64 ? presets::Platform::LinuxAarch64 : presets::Platform::MacosArm64;
    CHECK(default_auto_order(surface::dense, other, cpu_vendor::other, "openblas") ==
          default_auto_order(surface::dense, other, cpu_vendor::other, std::nullopt));

    harness h;
    h.platform = host;
    h.vendor = cpu_vendor::amd;
    SECTION("an order: source auto, beaten by a run-time auto_order") {
        h.build_order = "openblas,netlib";
        auto& r = h.make();
        auto c = r.view(surface::dense, width::lp64);
        CHECK(c.auto_order == std::vector<std::string>{"openblas", "netlib"});
        CHECK(c.auto_order_prov.src == source::auto_);
        CHECK(r.report(field::auto_order, surface::dense, width::lp64).value == "openblas,netlib");
        CHECK(r.report(field::auto_order, surface::dense, width::lp64).prov.src == source::auto_);

        h.env["BLASIUS_DENSE_LP64_AUTO_ORDER"] = "mkl";
        auto& r2 = h.make();
        c = r2.view(surface::dense, width::lp64);
        CHECK(c.auto_order == std::vector<std::string>{"mkl"});
        CHECK(c.auto_order_prov.src == source::env);
        CHECK(c.auto_order_prov.origin == "BLASIUS_DENSE_LP64_AUTO_ORDER");
        CHECK(r2.view(surface::dense, width::ilp64).auto_order == std::vector<std::string>{"openblas", "netlib"}); // per width
        const auto text = r2.explain();
        CHECK(text.find("  auto_order = mkl\n    source: env at BLASIUS_DENSE_LP64_AUTO_ORDER\n") != std::string::npos);
        CHECK(text.find("  auto_order = openblas,netlib\n    source: auto\n") != std::string::npos);

        // And from code, at the top tier.
        const std::string_view code[] = {"aocl"};
        REQUIRE(r2.auto_order(tier::application, slot::dense_lp64, code, lib_a).code == status::ok);
        CHECK(r2.view(surface::dense, width::lp64).auto_order == std::vector<std::string>{"aocl"});
        CHECK(r2.view(surface::dense, width::lp64).auto_order_prov.src == source::application);
    }
    SECTION("empty: auto has nothing to probe") {
        h.build_order = "";
        auto& r = h.make();
        const auto c = r.view(surface::dense, width::lp64);
        CHECK(c.auto_order.empty());
        CHECK(c.auto_order_prov.src == source::auto_);
        CHECK(r.explain().find("  auto_order = (empty)\n    source: auto\n") != std::string::npos);
    }
}

TEST_CASE("build_auto_order() is what this build was configured with", "[resolver][auto]") {
#ifdef BLASIUS_TEST_EXPECT_AUTO_ORDER
    REQUIRE(build_auto_order().has_value());
    CHECK(*build_auto_order() == BLASIUS_TEST_EXPECT_AUTO_ORDER);
#else
    CHECK_FALSE(build_auto_order().has_value()); // the table holds, as in published builds
#endif
}

TEST_CASE("specificity within one source: width-specific, then width-less, then all", "[resolver][specificity]") {
    SECTION("file") {
        harness h;
        h.env["BLASIUS_CONFIG"] = "/c.toml";
        h.files["/c.toml"] = "dense.all.provider = \"mkl\"\n"
                             "dense.provider = \"openblas\"\n"
                             "dense.lp64.provider = \"aocl\"\n";
        auto& r = h.make();
        const auto lp = r.view(surface::dense, width::lp64);
        const auto il = r.view(surface::dense, width::ilp64);
        CHECK(stated(lp.provider) == "aocl");
        // The width-less key targets the default width (lp64), so ILP64 gets `all`.
        CHECK(stated(il.provider) == "mkl");
        CHECK(lp.provider.prov.shadowed.size() == 2);
        CHECK(il.provider.prov.shadowed.empty());
    }
    SECTION("default_width redirects the width-less key") {
        harness h;
        h.env["BLASIUS_CONFIG"] = "/c.toml";
        h.env["BLASIUS_DEFAULT_WIDTH"] = "ilp64";
        h.files["/c.toml"] = "dense.all.provider = \"mkl\"\n"
                             "dense.provider = \"openblas\"\n"
                             "sparse.provider = \"mkl\"\n";
        auto& r = h.make();
        CHECK(stated(r.view(surface::dense, width::ilp64).provider) == "openblas");
        CHECK(stated(r.view(surface::dense, width::lp64).provider) == "mkl");
        CHECK(stated(r.view(surface::sparse, width::ilp64).provider) == "mkl");
        CHECK_FALSE(r.view(surface::sparse, width::lp64).provider.stated.has_identity());
    }
    SECTION("env") {
        harness h;
        h.env["BLASIUS_DENSE_ALL_PROVIDER"] = "mkl";
        h.env["BLASIUS_DENSE_PROVIDER"] = "openblas";
        h.env["BLASIUS_DENSE_ILP64_PROVIDER"] = "aocl";
        auto& r = h.make();
        CHECK(stated(r.view(surface::dense, width::ilp64).provider) == "aocl");
        CHECK(stated(r.view(surface::dense, width::lp64).provider) == "openblas");
    }
    SECTION("a width-less path is valid: it targets one width") {
        harness h;
        h.env["BLASIUS_DENSE_PROVIDER"] = "/opt/lib/libopenblas.so,suffix=64_";
        auto& r = h.make();
        CHECK(stated(r.view(surface::dense, width::lp64).provider) == "/opt/lib/libopenblas.so,suffix=64_");
    }
    SECTION("across sources, a less specific key in a higher source still wins") {
        harness h;
        h.env["BLASIUS_DENSE_ALL_PROVIDER"] = "mkl";
        h.env["BLASIUS_CONFIG"] = "/c.toml";
        h.files["/c.toml"] = "dense.lp64.provider = \"aocl\"\n";
        auto& r = h.make();
        CHECK(stated(r.view(surface::dense, width::lp64).provider) == "mkl");
    }
    SECTION("code: a specific request beats an `all` request in any order") {
        harness h;
        auto& r = h.make();
        REQUIRE(r.provider(tier::application, slot::dense_lp64, word("aocl"), lib_a).code == status::ok);
        REQUIRE(r.provider(tier::application, slot::dense_all, word("mkl"), lib_a).code == status::ok);
        CHECK(stated(r.view(surface::dense, width::lp64).provider) == "aocl");
        CHECK(stated(r.view(surface::dense, width::ilp64).provider) == "mkl");
    }
}

TEST_CASE("width_stated: only a key or request for one width states it", "[resolver][specificity]") {
    // The `preload` source takes an object no preset recognises only at a
    // width the configuration states.
    SECTION("env: width-specific, width-less and all") {
        harness h;
        h.env["BLASIUS_DENSE_ALL_PROVIDER"] = "preload";
        h.env["BLASIUS_DENSE_ILP64_PROVIDER"] = "preload";
        auto& r = h.make();
        CHECK(r.view(surface::dense, width::ilp64).provider.width_stated);
        CHECK_FALSE(r.view(surface::dense, width::lp64).provider.width_stated);
    }
    SECTION("the width-less key follows default_width but states no width") {
        harness h;
        h.env["BLASIUS_DENSE_PROVIDER"] = "preload";
        auto& r = h.make();
        const auto lp = r.view(surface::dense, width::lp64);
        CHECK(stated(lp.provider) == "preload");
        CHECK_FALSE(lp.provider.width_stated);
    }
    SECTION("file") {
        harness h;
        h.env["BLASIUS_CONFIG"] = "/c.toml";
        h.files["/c.toml"] = "dense.lp64.provider = \"preload\"\n";
        auto& r = h.make();
        CHECK(r.resolve(surface::dense, width::lp64).provider.width_stated);
        CHECK_FALSE(r.view(surface::dense, width::ilp64).provider.width_stated);
    }
    SECTION("code, and preview") {
        harness h;
        auto& r = h.make();
        REQUIRE(r.provider(tier::application, slot::dense_all, word("preload"), lib_a).code == status::ok);
        CHECK_FALSE(r.view(surface::dense, width::lp64).provider.width_stated);
        REQUIRE(r.provider(tier::consumer_default, slot::dense_lp64, word("mkl"), lib_a).code == status::ok);
        CHECK_FALSE(r.view(surface::dense, width::lp64).provider.width_stated); // the Application override wins
        REQUIRE(r.provider(tier::application, slot::dense_ilp64, word("preload"), lib_a).code == status::ok);
        CHECK(r.view(surface::dense, width::ilp64).provider.width_stated);
        CHECK(r.preview(field::provider, slot::dense_lp64, width::lp64, word("preload"))->width_stated);
        CHECK_FALSE(r.preview(field::provider, slot::dense_all, width::lp64, word("preload"))->width_stated);
    }
    SECTION("the Default search states nothing") {
        harness h;
        auto& r = h.make();
        CHECK_FALSE(r.view(surface::dense, width::lp64).provider.width_stated);
    }
}

TEST_CASE("no cross-Surface key", "[resolver][specificity]") {
    harness h;
    h.env["BLASIUS_PROVIDER"] = "mkl";
    h.env["BLASIUS_CONFIG"] = "/c.toml";
    h.files["/c.toml"] = "provider = \"mkl\"\n";
    auto& r = h.make();
    CHECK_FALSE(r.view(surface::dense, width::lp64).provider.stated.has_identity());
    CHECK_FALSE(r.view(surface::sparse, width::lp64).provider.stated.has_identity());
    CHECK(h.logged(log_level::warning, "unknown key 'provider'"));
}

TEST_CASE("`all` with a path is refused", "[resolver][specificity]") {
    harness h;
    auto& r = h.make();
    provider_spec p;
    p.path = "/opt/lib/libopenblas.so";
    CHECK(r.provider(tier::application, slot::dense_all, p, lib_a).code == status::bad_value);
    CHECK(r.provider(tier::consumer_default, slot::sparse_all, p, lib_a).code == status::bad_value);
    CHECK(r.provider(tier::application, slot::dense_lp64, p, lib_a).code == status::ok);
    CHECK(r.provider(tier::application, slot::dense_all, word("mkl"), lib_a).code == status::ok);
    provider_spec l;
    l.lib = "libopenblas.so.0";
    CHECK(r.provider(tier::application, slot::dense_all, l, lib_a).code == status::bad_value);

    harness h2;
    h2.env["BLASIUS_DENSE_ALL_PROVIDER"] = "/opt/lib/libopenblas.so";
    h2.env["BLASIUS_DENSE_ILP64_PROVIDER"] = "mkl";
    h2.env["BLASIUS_CONFIG"] = "/c.toml";
    h2.files["/c.toml"] = "sparse.all.provider = \"/x/libsparse.so\"\n";
    auto& r2 = h2.make();
    CHECK_FALSE(r2.view(surface::dense, width::lp64).provider.stated.has_identity());
    CHECK(stated(r2.view(surface::dense, width::ilp64).provider) == "mkl");
    CHECK_FALSE(r2.view(surface::sparse, width::lp64).provider.stated.has_identity());
    CHECK(h2.logged(log_level::warning, "BLASIUS_DENSE_ALL_PROVIDER"));
    CHECK(h2.logged(log_level::warning, "set the LP64 and ILP64 providers separately"));
    CHECK(h2.logged(log_level::warning, "/c.toml:1"));
    const auto lp = r2.view(surface::dense, width::lp64);
    REQUIRE(lp.provider.prov.shadowed.size() == 1);
    CHECK(lp.provider.prov.shadowed[0].why == shadowed_request::reason::rejected);
}

TEST_CASE("an identity with no name, path or lib is rejected whole", "[resolver][identity]") {
    harness h;
    h.env["BLASIUS_DENSE_LP64_PROVIDER"] = "threading=serial";
    h.env["BLASIUS_CONFIG"] = "/c.toml";
    h.files["/c.toml"] = "dense.lp64.provider = \"openblas\"\n";
    auto& r = h.make();
    // The env entry is dropped, so the file's identity stands.
    CHECK(stated(r.view(surface::dense, width::lp64).provider) == "openblas");
    CHECK(h.logged(log_level::warning, "BLASIUS_DENSE_LP64_PROVIDER"));

    provider_spec none;
    none.threading = threading::serial;
    CHECK(r.provider(tier::application, slot::dense_lp64, none, lib_a).code == status::incomplete_identity);
    CHECK(r.provider(tier::consumer_default, slot::dense_lp64, provider_spec{}, lib_a).code == status::incomplete_identity);
}

TEST_CASE("lib= is refused where the platform does not accept it", "[resolver][identity]") {
    harness h;
    h.lib_ok = false;
    h.env["BLASIUS_DENSE_LP64_PROVIDER"] = "openblas";
    h.env["BLASIUS_BLAS_LIB"] = "libopenblas.so.0";
    auto& r = h.make();
    provider_spec l;
    l.lib = "libopenblas.so.0";
    CHECK(r.provider(tier::application, slot::dense_lp64, l, lib_a).code == status::bad_value);
    CHECK(stated(r.view(surface::dense, width::lp64).provider) == "openblas");

    harness h2;
    h2.lib_ok = false;
    h2.env["BLASIUS_DENSE_LP64_PROVIDER"] = "lib=libopenblas.so.0";
    auto& r2 = h2.make();
    CHECK_FALSE(r2.view(surface::dense, width::lp64).provider.stated.has_identity());
    CHECK(h2.logged(log_level::warning, "lib= is not accepted"));
}

TEST_CASE("name-decoration keys are refused on auto from every source", "[resolver][identity][auto]") {
    // Each word auto tries carries its own decoration, so a
    // prefix or suffix on auto can never mean one thing. Refused like path=
    // on auto: bad_value, the entry dropped, the key named.
    const std::pair<const char*, std::string_view provider_spec::*> keys[] = {
        {"prefix",         &provider_spec::prefix        },
        {"suffix",         &provider_spec::suffix        },
        {"fortran_prefix", &provider_spec::fortran_prefix},
        {"fortran_suffix", &provider_spec::fortran_suffix},
    };
    for (const auto& [key, member] : keys) {
        const std::string text = std::string("auto,") + key + "=64_";
        const std::string named = std::string(key) + "= is not accepted on auto";
        INFO(text);

        // The parser is syntax only: the spec parses.
        std::string storage;
        const auto parsed = provider_spec::parse(text, storage);
        REQUIRE(parsed.has_value());

        // Environment: rejected and dropped, the file's value stands, the key is named.
        harness h;
        h.env["BLASIUS_DENSE_LP64_PROVIDER"] = text;
        h.env["BLASIUS_CONFIG"] = "/c.toml";
        h.files["/c.toml"] = "dense.lp64.provider = \"openblas\"\n";
        auto& r = h.make();
        const auto v = r.view(surface::dense, width::lp64);
        CHECK(stated(v.provider) == "openblas");
        REQUIRE(v.provider.prov.shadowed.size() == 1);
        CHECK(v.provider.prov.shadowed[0].why == shadowed_request::reason::rejected);
        CHECK(h.logged(log_level::warning, "BLASIUS_DENSE_LP64_PROVIDER: " + named));

        // Config file, a widthless key and an `all` key: the same.
        harness hf;
        hf.env["BLASIUS_CONFIG"] = "/c.toml";
        std::string toml = "dense.provider = \"";
        toml += text;
        toml += "\"\nsparse.all.provider = \"";
        toml += text;
        toml += "\"\n";
        hf.files["/c.toml"] = std::move(toml);
        auto& rf = hf.make();
        CHECK(rf.view(surface::dense, width::lp64).provider.from_default_search);
        CHECK(rf.view(surface::sparse, width::ilp64).provider.from_default_search);
        CHECK(hf.logged(log_level::warning, "/c.toml:1: " + named));
        CHECK(hf.logged(log_level::warning, "/c.toml:2: " + named));

        // Code, typed and as text, on a width and on `all`; the status path= on auto gets.
        provider_spec spec = *parsed;
        CHECK(spec.*member == "64_");
        for (const auto s : {slot::dense_lp64, slot::dense_all, slot::sparse_ilp64}) {
            CHECK(r.provider(tier::application, s, spec, lib_a).code == status::bad_value);
            CHECK(r.provider(tier::consumer_default, s, spec, lib_a).code == status::bad_value);
        }
        CHECK(r.apply_text(tier::application, "dense.ilp64.provider", text, lib_a).code == status::bad_value);
        const auto pv = r.preview(field::provider, slot::dense_lp64, width::lp64, spec);
        REQUIRE_FALSE(pv.has_value());
        CHECK(pv.error() == status::bad_value);
        CHECK(stated(r.view(surface::dense, width::lp64).provider) == "openblas");

        // The canonical check names the key for every caller.
        const auto why = detail::check_spec(spec, false, detail::level::specific, true);
        REQUIRE_FALSE(why.has_value());
        CHECK(why.error().code == status::bad_value);
        CHECK(why.error().why.starts_with(named));
    }

    // The same status as path= on auto.
    harness h;
    auto& r = h.make();
    provider_spec with_path = word("auto");
    with_path.path = "/opt/lib/libfoo.so";
    CHECK(r.provider(tier::application, slot::dense_lp64, with_path, lib_a).code == status::bad_value);

    // Pass-through keys still work on auto, and a named word keeps its decoration.
    CHECK(r.apply_text(tier::application, "dense.lp64.provider", "auto,threading=serial,binding=runtime_load", lib_a).code == status::ok);
    CHECK(r.apply_text(tier::application, "dense.ilp64.provider", "openblas,suffix=64_", lib_a).code == status::ok);
    CHECK(stated(r.view(surface::dense, width::lp64).provider) == "auto,binding=runtime_load,threading=serial");
    CHECK(stated(r.view(surface::dense, width::ilp64).provider) == "openblas,suffix=64_");
}

TEST_CASE("explain shows a refused decoration key on auto as it shows path= on auto", "[resolver][explain][auto]") {
    harness h;
    h.env["BLASIUS_DENSE_LP64_PROVIDER"] = "auto,suffix=64_";
    h.env["BLASIUS_DENSE_ILP64_PROVIDER"] = "auto,path=/opt/lib/libfoo.so";
    auto& r = h.make();
    const std::string text = r.explain();
    INFO(text);
    CHECK(text.find("    shadowed: env 'auto,suffix=64_' at BLASIUS_DENSE_LP64_PROVIDER: rejected (suffix= is not accepted on auto") !=
          std::string::npos);
    CHECK(text.find("    shadowed: env 'auto,path=/opt/lib/libfoo.so' at BLASIUS_DENSE_ILP64_PROVIDER: rejected (") != std::string::npos);
    for (const auto w : {width::lp64, width::ilp64}) {
        const auto p = r.view(surface::dense, w).provider;
        CHECK(p.from_default_search);
        REQUIRE(p.prov.shadowed.size() == 1);
        CHECK(p.prov.shadowed[0].why == shadowed_request::reason::rejected);
    }
}

TEST_CASE("alias: BLASIUS_BLAS_PREFIX and _SUFFIX never compose into an auto spec", "[resolver][alias][auto]") {
    // The deprecated names build a path or lib= identity, never a word, and a
    // provider set by the new names beats them whole (no merge). So the
    // decoration refusal on auto has nothing to catch here.
    harness h;
    h.env["BLASIUS_BLAS_PREFIX"] = "scipy_";
    h.env["BLASIUS_BLAS_SUFFIX"] = "64_";
    h.env["BLASIUS_DENSE_PROVIDER"] = "auto";
    auto& r = h.make();
    CHECK(stated(r.view(surface::dense, width::lp64).provider) == "auto");
    CHECK(h.logged(log_level::info, "ignored: BLASIUS_DENSE_PROVIDER is set"));

    harness h2;
    h2.env["BLASIUS_BLAS_LIB"] = "/p/libscipy_openblas64_.so";
    h2.env["BLASIUS_BLAS_SUFFIX"] = "64_";
    h2.env["BLASIUS_DENSE_LP64_PROVIDER"] = "auto";
    auto& r2 = h2.make();
    // The per-width auto beats the deprecated identity whole: it stays shadowed, unmerged.
    const auto lp = r2.view(surface::dense, width::lp64).provider;
    CHECK(stated(lp) == "auto");
    CHECK(std::ranges::any_of(lp.prov.shadowed, [](const shadowed_request& s) {
        return s.value == "/p/libscipy_openblas64_.so,suffix=64_" && s.origin == "BLASIUS_BLAS_LIB+BLASIUS_BLAS_SUFFIX";
    }));
}

// ---------------------------------------------------------------------------

TEST_CASE("statuses: each is produced", "[resolver][status]") {
    harness h;
    auto& r = h.make();
    // ok
    CHECK(r.provider(tier::consumer_default, slot::dense_lp64, word("mkl"), lib_a).code == status::ok);
    CHECK(r.threads(tier::application, 4, lib_a).code == status::ok);
    // shadowed: a differing Consumer default; the first writer wins
    CHECK(r.provider(tier::consumer_default, slot::dense_lp64, word("openblas"), lib_b).code == status::shadowed);
    // the same value is not a conflict
    CHECK(r.provider(tier::consumer_default, slot::dense_lp64, word("mkl"), lib_b).code == status::ok);
    // incomplete_identity, bad_value, unknown_key
    CHECK(r.provider(tier::application, slot::dense_lp64, provider_spec{}, lib_a).code == status::incomplete_identity);
    CHECK(r.threads(tier::application, -1, lib_a).code == status::bad_value);
    CHECK(r.apply_text(tier::application, "dense.lp64.provider", "mkl,bogus=1", lib_a).code == status::unknown_key);
    CHECK(r.apply_text(tier::application, "dense.nowhere.provider", "mkl", lib_a).code == status::unknown_key);
    CHECK(r.apply_text(tier::application, "threads", "lots", lib_a).code == status::bad_value);
    CHECK(r.apply_text(tier::consumer_default, "dense.lp64.provider", "", lib_a).code == status::incomplete_identity);
    // already_resolved
    const auto c = r.resolve(surface::dense, width::lp64);
    CHECK(stated(c.provider) == "mkl");
    CHECK(r.provider(tier::consumer_default, slot::dense_lp64, word("aocl"), lib_b).code == status::already_resolved);
    CHECK(r.threads(tier::consumer_default, 8, lib_b).code == status::already_resolved);
    CHECK(r.set_config_text("threads = 1\n").error() == status::already_resolved);
    CHECK(r.set_config_file("/x.toml").error() == status::already_resolved);
    // Other Slots are still open.
    CHECK(r.provider(tier::consumer_default, slot::dense_ilp64, word("aocl"), lib_b).code == status::ok);
}

TEST_CASE("conflicting Consumer defaults: first wins, the Warning names both callers", "[resolver][status]") {
    harness h;
    auto& r = h.make();
    REQUIRE(r.provider(tier::consumer_default, slot::dense_lp64, word("accelerate"), lib_a).code == status::ok);
    REQUIRE(r.provider(tier::consumer_default, slot::dense_lp64, word("openblas"), lib_b).code == status::shadowed);
    REQUIRE(h.logs.size() == 1);
    CHECK(h.logs[0].first == log_level::warning);
    const std::string& m = h.logs[0].second;
    CHECK(m.find("libA.so") != std::string::npos);
    CHECK(m.find("libB.so") != std::string::npos);
    CHECK(m.find("accelerate") != std::string::npos);
    CHECK(m.find("openblas") != std::string::npos);
    CHECK(m.find("BLASIUS_DENSE_LP64_PROVIDER") != std::string::npos);

    const auto c = r.resolve(surface::dense, width::lp64);
    CHECK(stated(c.provider) == "accelerate");
    CHECK(c.provider.prov.caller == lib_a);
    REQUIRE(c.provider.prov.shadowed.size() == 1);
    CHECK(c.provider.prov.shadowed[0].why == shadowed_request::reason::conflict);
    CHECK(c.provider.prov.shadowed[0].caller == lib_b);
    CHECK(c.provider.prov.shadowed[0].value == "openblas");
}

TEST_CASE("late Consumer defaults never apply: Warning when they differ, Info when they match", "[resolver][status]") {
    harness h;
    auto& r = h.make();
    REQUIRE(r.provider(tier::consumer_default, slot::dense_lp64, word("mkl"), lib_a).code == status::ok);
    (void)r.resolve(surface::dense, width::lp64);
    h.logs.clear();
    CHECK(r.provider(tier::consumer_default, slot::dense_lp64, word("openblas"), lib_b).code == status::already_resolved);
    CHECK(h.logged(log_level::warning, "libB.so"));
    CHECK(h.logged(log_level::warning, "arrived after the configuration resolved"));
    h.logs.clear();
    CHECK(r.provider(tier::consumer_default, slot::dense_lp64, word("mkl"), lib_b).code == status::already_resolved);
    CHECK_FALSE(h.logged_any("conflicting"));
    CHECK(h.logged(log_level::info, "matches the active value"));

    const auto c = r.view(surface::dense, width::lp64);
    CHECK(stated(c.provider) == "mkl");
    CHECK(c.resolved);
    bool saw_late = false;
    for (const auto& s : c.provider.prov.shadowed) {
        saw_late = saw_late || s.why == shadowed_request::reason::late;
    }
    CHECK(saw_late);
}

TEST_CASE("an `all` Consumer default that arrives when one width has resolved still serves the other", "[resolver][status]") {
    harness h;
    auto& r = h.make();
    (void)r.resolve(surface::dense, width::lp64);
    CHECK(r.provider(tier::consumer_default, slot::dense_all, word("mkl"), lib_a).code == status::already_resolved);
    CHECK_FALSE(r.view(surface::dense, width::lp64).provider.stated.has_identity());
    CHECK(stated(r.view(surface::dense, width::ilp64).provider) == "mkl");
}

TEST_CASE("an Application override after resolution applies and says so", "[resolver][status]") {
    harness h;
    auto& r = h.make();
    REQUIRE(r.provider(tier::consumer_default, slot::dense_lp64, word("mkl"), lib_a).code == status::ok);
    (void)r.resolve(surface::dense, width::lp64);
    const outcome o = r.provider(tier::application, slot::dense_lp64, word("openblas"), lib_b);
    CHECK(o.code == status::ok);
    CHECK(o.post_resolution); // the caller performs the Swap
    const auto c = r.view(surface::dense, width::lp64);
    CHECK(stated(c.provider) == "openblas");
    CHECK(c.provider.prov.src == source::application);
    CHECK(c.provider.prov.caller == lib_b);
    // Another field applies from then on too.
    CHECK(r.threads(tier::application, 3, lib_b).post_resolution);
    CHECK(r.process_view().threads.value == 3);
    // Before resolution it is not a post-resolution request.
    CHECK_FALSE(r.provider(tier::application, slot::sparse_lp64, word("mkl"), lib_b).post_resolution);
}

TEST_CASE("Application override and Consumer default are told apart by tier, not order", "[resolver][status]") {
    harness h;
    h.env["BLASIUS_THREADS"] = "2";
    auto& r = h.make();
    REQUIRE(r.threads(tier::consumer_default, 16, lib_a).code == status::ok);
    CHECK(r.process_view().threads.value == 2); // env beats a Consumer default
    REQUIRE(r.threads(tier::application, 6, lib_b).code == status::ok);
    CHECK(r.process_view().threads.value == 6); // an Application override beats env
}

// ---------------------------------------------------------------------------

TEST_CASE("env and file values: bad values drop the entry, unknown keys warn, nothing aborts", "[resolver][source]") {
    harness h;
    h.env["BLASIUS_THREADS"] = "many";
    h.env["BLASIUS_LOAD"] = "sometimes";
    h.env["BLASIUS_ON_MISSING"] = "abort";
    h.env["BLASIUS_CONFIG"] = "/c.toml";
    h.files["/c.toml"] = "threads = 5\n"
                         "nancheck = \"maybe\"\n"
                         "wat = 1\n"
                         "dense.lp64.auto_order = \"mkl\"\n"
                         "row_major = \"fast\"\n"
                         "dense.ilp64.auto_order = [\"mkl\", \"not a word\"]\n"
                         "preload = [\"named\", \"global\"]\n";
    auto& r = h.make();
    const auto p = r.process_view();
    CHECK(p.threads.value == 5); // env's bad value was dropped; the file's stands
    CHECK(p.threads.prov.src == source::file);
    CHECK(p.on_missing.value == on_missing::abort);
    CHECK(p.load.value == load_mode::lazy);
    CHECK_FALSE(p.nancheck.value.has_value());
    CHECK(p.row_major.value == row_major::fast);
    CHECK(p.preload.value == (preload_named | preload_global));
    CHECK(h.logged(log_level::warning, "BLASIUS_THREADS"));
    CHECK(h.logged(log_level::warning, "BLASIUS_LOAD"));
    CHECK(h.logged(log_level::warning, "/c.toml:2"));
    CHECK(h.logged(log_level::warning, "unknown key 'wat'"));
    CHECK(h.logged(log_level::warning, "/c.toml:4"));
    CHECK(h.logged(log_level::warning, "/c.toml:6"));
    // The dropped entries are visible as rejected.
    REQUIRE(p.threads.prov.shadowed.size() == 1);
    CHECK(p.threads.prov.shadowed[0].why == shadowed_request::reason::rejected);
}

TEST_CASE("adapter_pin_libs: every source sets the list, the tiers rank as for any field, and bad values are dropped",
          "[resolver][source][adapter_pin_libs]") {
    const auto libs = [](const process_config& p) { return p.adapter_pin_libs.value; };
    using list = std::vector<std::string>;
    {
        harness h;
        auto& r = h.make();
        CHECK(libs(r.process_view()).empty()); // unset: no pin libraries
        CHECK(r.process_view().adapter_pin_libs.prov.src == source::default_search);
    }
    {
        harness h; // env: a comma-separated list, in order
        h.env["BLASIUS_ADAPTER_PIN_LIBS"] = "/p/a.so,/p/b.so";
        auto& r = h.make();
        const auto p = r.process_view();
        CHECK(libs(p) == list{"/p/a.so", "/p/b.so"});
        CHECK(p.adapter_pin_libs.prov.src == source::env);
        CHECK(p.adapter_pin_libs.prov.origin == "BLASIUS_ADAPTER_PIN_LIBS");
    }
    {
        harness h; // file: a string, or an array of strings
        h.env["BLASIUS_CONFIG"] = "/c.toml";
        h.files["/c.toml"] = "adapter_pin_libs = [\"/p/c.so\", \"/p/d.so\"]\n";
        auto& r = h.make();
        const auto p = r.process_view();
        CHECK(libs(p) == list{"/p/c.so", "/p/d.so"});
        CHECK(p.adapter_pin_libs.prov.src == source::file);
    }
    {
        harness h;
        h.env["BLASIUS_CONFIG"] = "/c.toml";
        h.files["/c.toml"] = "adapter_pin_libs = \"/p/e.so,/p/f.so\"\n";
        auto& r = h.make();
        CHECK(libs(r.process_view()) == list{"/p/e.so", "/p/f.so"});
    }
    {
        harness h; // precedence: Application override > env > file > Consumer default
        h.env["BLASIUS_CONFIG"] = "/c.toml";
        h.files["/c.toml"] = "adapter_pin_libs = [\"/p/file.so\"]\n";
        auto& r = h.make();
        const std::array<std::string_view, 1> consumer{"/p/consumer.so"};
        const std::array<std::string_view, 1> app{"/p/app.so"};
        REQUIRE(r.adapter_pin_libs(tier::consumer_default, consumer, lib_a).code == status::ok);
        CHECK(libs(r.process_view()) == list{"/p/file.so"});
        h.env["BLASIUS_ADAPTER_PIN_LIBS"] = "/p/env.so";
        auto& r2 = h.make();
        CHECK(libs(r2.process_view()) == list{"/p/env.so"});
        REQUIRE(r2.adapter_pin_libs(tier::application, app, lib_b).code == status::ok);
        const auto p = r2.process_view();
        CHECK(libs(p) == list{"/p/app.so"});
        CHECK(p.adapter_pin_libs.prov.src == source::application);
        CHECK(p.adapter_pin_libs.prov.shadowed.size() >= 2);
        // An empty list clears the field at that tier.
        REQUIRE(r2.adapter_pin_libs(tier::application, {}, lib_b).code == status::ok);
        CHECK(libs(r2.process_view()).empty());
    }
    {
        harness h; // a bad value is dropped and logged, never applied
        h.env["BLASIUS_ADAPTER_PIN_LIBS"] = "/p/a.so,,/p/b.so";
        auto& r = h.make();
        CHECK(libs(r.process_view()).empty());
        CHECK(h.logged(log_level::warning, "BLASIUS_ADAPTER_PIN_LIBS"));
        const std::array<std::string_view, 1> comma{"/p/a.so,/p/b.so"};
        const std::array<std::string_view, 1> blank{""};
        CHECK(r.adapter_pin_libs(tier::application, comma, lib_a).code == status::bad_value);
        CHECK(r.adapter_pin_libs(tier::application, blank, lib_a).code == status::bad_value);
    }
}

TEST_CASE("log_sink and BLASIUS_LOG_SINK are reserved: a Warning, and nothing changes", "[resolver][source][log_sink]") {
    harness h;
    h.env["BLASIUS_LOG_SINK"] = "syslog";
    h.env["BLASIUS_CONFIG"] = "/c.toml";
    h.files["/c.toml"] = "threads = 2\nlog_sink = \"syslog\"\n";
    auto& r = h.make();
    const auto p = r.process_view();
    CHECK(p.threads.value == 2); // the rest of the file applies
    CHECK(h.logged(log_level::warning, "BLASIUS_LOG_SINK is reserved, not implemented"));
    CHECK(h.logged(log_level::warning, "/c.toml:2: log_sink is reserved, not implemented; entry ignored"));
    CHECK_FALSE(h.logged(log_level::warning, "unknown key"));
    REQUIRE(h.events.size() == h.logs.size());
    for (std::size_t i = 0; i < h.logs.size(); ++i) {
        if (h.logs[i].second.find("reserved") != std::string::npos) { CHECK(h.events[i] == BLASIUS_LOG_EVENT_CONFIG_IGNORED); }
    }
    // The text API knows no such key either.
    CHECK(r.apply_text(tier::application, "log_sink", "syslog").code == status::unknown_key);
}

TEST_CASE("resolver messages carry an event and, for a Slot field, the Slot", "[resolver][log_sink]") {
    std::vector<log_entry> seen;
    resolver_options o;
    o.getenv_fn = [](const char*) -> const char* { return nullptr; };
    o.read_file = [](const std::string&, std::string&) { return false; };
    o.sink = [&](const log_entry& m) { seen.push_back(m); };
    resolver r(std::move(o));
    provider_spec a{};
    a.name = "mkl";
    provider_spec b{};
    b.name = "aocl";
    CHECK(r.threads(tier::consumer_default, 2).code == status::ok);
    CHECK(r.threads(tier::consumer_default, 3).code == status::shadowed);
    CHECK(r.provider(tier::consumer_default, slot::dense_ilp64, a).code == status::ok);
    CHECK(r.provider(tier::consumer_default, slot::dense_ilp64, b).code == status::shadowed);
    CHECK(r.provider(tier::consumer_default, slot::sparse_all, a).code == status::ok);
    CHECK(r.provider(tier::consumer_default, slot::sparse_all, b).code == status::shadowed);
    REQUIRE(seen.size() == 3);
    for (const auto& m : seen) {
        CHECK(m.event == BLASIUS_LOG_EVENT_CONSUMER_DEFAULT_CONFLICT);
    }
    CHECK(seen[0].slot == BLASIUS_SLOT_NONE); // threads is process-wide
    CHECK(seen[1].slot == BLASIUS_DENSE_ILP64);
    CHECK(seen[2].slot == BLASIUS_SPARSE_ALL);
}

TEST_CASE("a config file that is not valid is ignored whole, with a Warning", "[resolver][source]") {
    harness h;
    h.env["BLASIUS_CONFIG"] = "/c.toml";
    h.files["/c.toml"] = "threads = 3\nthis is not toml\n";
    h.env["BLASIUS_ON_MISSING"] = "abort";
    auto& r = h.make();
    const auto p = r.process_view();
    CHECK_FALSE(p.threads.value.has_value());
    CHECK(p.on_missing.value == on_missing::abort);
    CHECK(h.logged(log_level::warning, "/c.toml:2"));
    CHECK(h.logged(log_level::warning, "config file ignored"));
}

TEST_CASE("an empty env value is the same as unset", "[resolver][source]") {
    harness h;
    h.env["BLASIUS_THREADS"] = "";
    h.env["BLASIUS_DENSE_PROVIDER"] = "";
    auto& r = h.make();
    CHECK_FALSE(r.process_view().threads.value.has_value());
    CHECK_FALSE(r.view(surface::dense, width::lp64).provider.stated.has_identity());
    CHECK(h.logs.empty());
}

// ---------------------------------------------------------------------------
// Deprecated aliases

TEST_CASE("alias: BLASIUS_BLAS_LIB with a path", "[resolver][alias]") {
    harness h;
    h.env["BLASIUS_BLAS_LIB"] = "/p/libscipy_openblas.so";
    auto& r = h.make();
    const auto c = r.view(surface::dense, width::lp64);
    CHECK(stated(c.provider) == "/p/libscipy_openblas.so");
    CHECK(c.provider.prov.src == source::env);
    CHECK(c.provider.prov.origin == "BLASIUS_BLAS_LIB");
    CHECK(h.logged(log_level::info, "BLASIUS_BLAS_LIB is deprecated; use BLASIUS_DENSE_PROVIDER"));
    // Width-less: it does not touch the other width.
    CHECK_FALSE(r.view(surface::dense, width::ilp64).provider.stated.has_identity());
}

TEST_CASE("alias: BLASIUS_BLAS_LIB without a slash is lib=", "[resolver][alias]") {
    harness h;
    h.env["BLASIUS_BLAS_LIB"] = "libopenblas.so.0";
    auto& r = h.make();
    const auto c = r.view(surface::dense, width::lp64);
    if (!lib_key_supported) { // refused as lib= itself is
        CHECK_FALSE(c.provider.stated.has_identity());
        return;
    }
    REQUIRE(c.provider.stated.lib.has_value());
    CHECK(*c.provider.stated.lib == "libopenblas.so.0");
    CHECK_FALSE(c.provider.stated.path.has_value());
    CHECK(stated(c.provider) == "lib=libopenblas.so.0");
}

TEST_CASE("alias: _LIB, _PREFIX and _SUFFIX combine into one env-rank identity", "[resolver][alias]") {
    harness h;
    h.env["BLASIUS_BLAS_LIB"] = "/p/libscipy_openblas64_.so";
    h.env["BLASIUS_BLAS_PREFIX"] = "scipy_";
    h.env["BLASIUS_BLAS_SUFFIX"] = "64_";
    h.env["BLASIUS_CONFIG"] = "/c.toml";
    h.files["/c.toml"] = "dense.provider = \"openblas,threading=serial\"\n";
    auto& r = h.make();
    const auto c = r.view(surface::dense, width::lp64);
    CHECK(stated(c.provider) == "/p/libscipy_openblas64_.so,prefix=scipy_,suffix=64_");
    CHECK(c.provider.prov.src == source::env); // beats the file, whole
    CHECK(c.provider.stated.threading == threading::unset);
    CHECK(h.logged(log_level::info, "BLASIUS_BLAS_PREFIX is deprecated"));
    CHECK(h.logged(log_level::info, "BLASIUS_BLAS_SUFFIX is deprecated"));
}

TEST_CASE("alias: a prefix or suffix with no library is an incomplete identity", "[resolver][alias]") {
    harness h;
    h.env["BLASIUS_BLAS_PREFIX"] = "scipy_";
    auto& r = h.make();
    CHECK_FALSE(r.view(surface::dense, width::lp64).provider.stated.has_identity());
    CHECK(h.logged(log_level::warning, "BLASIUS_BLAS_LIB is not set"));
}

TEST_CASE("alias: the new name wins over BLASIUS_BLAS_*", "[resolver][alias]") {
    harness h;
    h.env["BLASIUS_BLAS_LIB"] = "/p/old.so";
    h.env["BLASIUS_BLAS_PREFIX"] = "old_";
    h.env["BLASIUS_DENSE_PROVIDER"] = "mkl";
    auto& r = h.make();
    const auto c = r.view(surface::dense, width::lp64);
    CHECK(stated(c.provider) == "mkl");
    CHECK(c.provider.prov.origin == "BLASIUS_DENSE_PROVIDER");
    CHECK(c.provider.prov.shadowed.empty()); // ignored, not merged
    CHECK(h.logged(log_level::info, "BLASIUS_BLAS_LIB is deprecated"));
    CHECK(h.logged(log_level::info, "ignored: BLASIUS_DENSE_PROVIDER is set"));
}

TEST_CASE("alias: BLASIUS_INDEX_WIDTH is default_width", "[resolver][alias]") {
    harness h;
    h.env["BLASIUS_INDEX_WIDTH"] = "ilp64";
    h.env["BLASIUS_DENSE_PROVIDER"] = "mkl";
    auto& r = h.make();
    CHECK(r.process_view().default_width.value == width::ilp64);
    CHECK(r.process_view().default_width.prov.origin == "BLASIUS_INDEX_WIDTH");
    CHECK(stated(r.view(surface::dense, width::ilp64).provider) == "mkl");
    CHECK_FALSE(r.view(surface::dense, width::lp64).provider.stated.has_identity());
    CHECK(h.logged(log_level::info, "BLASIUS_INDEX_WIDTH is deprecated; use BLASIUS_DEFAULT_WIDTH"));
}

TEST_CASE("alias: BLASIUS_DEFAULT_WIDTH wins over BLASIUS_INDEX_WIDTH", "[resolver][alias]") {
    harness h;
    h.env["BLASIUS_INDEX_WIDTH"] = "ilp64";
    h.env["BLASIUS_DEFAULT_WIDTH"] = "lp64";
    auto& r = h.make();
    CHECK(r.process_view().default_width.value == width::lp64);
    CHECK(r.process_view().default_width.prov.origin == "BLASIUS_DEFAULT_WIDTH");
    CHECK(h.logged(log_level::info, "BLASIUS_INDEX_WIDTH ignored"));
}

TEST_CASE("alias: BLASIUS_THREADING warns and is ignored", "[resolver][alias]") {
    harness h;
    h.env["BLASIUS_THREADING"] = "openmp";
    auto& r = h.make();
    const auto p = r.process_view();
    CHECK(p.threads.prov.src == source::default_search);
    CHECK_FALSE(r.view(surface::dense, width::lp64).provider.stated.has_identity());
    CHECK(h.logged(log_level::warning, "BLASIUS_THREADING is deprecated and ignored"));
}

TEST_CASE("alias: BLASIUS_SPARSE_BACKEND", "[resolver][alias]") {
    harness h;
    h.env["BLASIUS_SPARSE_BACKEND"] = "mkl";
    auto& r = h.make();
    const auto c = r.view(surface::sparse, width::lp64);
    CHECK(stated(c.provider) == "mkl");
    CHECK(c.provider.prov.origin == "BLASIUS_SPARSE_BACKEND");
    CHECK(h.logged(log_level::info, "BLASIUS_SPARSE_BACKEND is deprecated; use BLASIUS_SPARSE_PROVIDER"));
}

TEST_CASE("alias: BLASIUS_SPARSE_MKL_LIB with mkl, as a path and as lib=", "[resolver][alias]") {
    {
        harness h;
        h.env["BLASIUS_SPARSE_BACKEND"] = "mkl";
        h.env["BLASIUS_SPARSE_MKL_LIB"] = "/opt/mkl/libmkl_rt.so.3";
        auto& r = h.make();
        CHECK(stated(r.view(surface::sparse, width::lp64).provider) == "/opt/mkl/libmkl_rt.so.3");
        CHECK(h.logged(log_level::info, "BLASIUS_SPARSE_MKL_LIB is deprecated"));
    }
    {
        harness h;
        h.env["BLASIUS_SPARSE_BACKEND"] = "mkl";
        h.env["BLASIUS_SPARSE_MKL_LIB"] = "libmkl_rt.so.3";
        auto& r = h.make();
        // Refused where lib= itself is, and the Slot then has no provider stated.
        CHECK(stated(r.view(surface::sparse, width::lp64).provider) == (lib_key_supported ? "lib=libmkl_rt.so.3" : ""));
    }
    {
        // On its own it did nothing before, and does nothing now.
        harness h;
        h.env["BLASIUS_SPARSE_MKL_LIB"] = "/opt/mkl/libmkl_rt.so.3";
        auto& r = h.make();
        CHECK_FALSE(r.view(surface::sparse, width::lp64).provider.stated.has_identity());
    }
    {
        // reference is a word too.
        harness h;
        h.env["BLASIUS_SPARSE_BACKEND"] = "reference";
        auto& r = h.make();
        CHECK(stated(r.view(surface::sparse, width::lp64).provider) == "reference");
    }
}

TEST_CASE("alias: the new sparse name wins over the old names", "[resolver][alias]") {
    harness h;
    h.env["BLASIUS_SPARSE_BACKEND"] = "mkl";
    h.env["BLASIUS_SPARSE_MKL_LIB"] = "/x/libmkl_rt.so";
    h.env["BLASIUS_SPARSE_PROVIDER"] = "reference";
    auto& r = h.make();
    const auto c = r.view(surface::sparse, width::lp64);
    CHECK(stated(c.provider) == "reference");
    CHECK(c.provider.prov.shadowed.empty());
    CHECK(h.logged(log_level::info, "ignored: BLASIUS_SPARSE_PROVIDER is set"));
}

// ---------------------------------------------------------------------------
// Discovery

TEST_CASE("discovery: injected, then BLASIUS_CONFIG, then next to the library; first hit wins", "[resolver][discovery]") {
    const char* const lib_file = "/fake/prefix/lib/../etc/blasius/blasius.toml";
    SECTION("step 2 is used when nothing else is set") {
        harness h;
        h.files[lib_file] = "threads = 3\n";
        auto& r = h.make();
        const auto p = r.process_view();
        CHECK(p.threads.value == 3);
        CHECK(p.threads.prov.origin == std::string(lib_file) + ":1");
    }
    SECTION("BLASIUS_CONFIG beats step 2, and the files are never merged") {
        harness h;
        h.files[lib_file] = "threads = 3\non_missing = \"abort\"\n";
        h.files["/mine.toml"] = "threads = 9\n";
        h.env["BLASIUS_CONFIG"] = "/mine.toml";
        auto& r = h.make();
        const auto p = r.process_view();
        CHECK(p.threads.value == 9);
        CHECK(p.on_missing.value == on_missing::baseline);
    }
    SECTION("an empty BLASIUS_CONFIG means no file") {
        harness h;
        h.files[lib_file] = "threads = 3\n";
        h.env["BLASIUS_CONFIG"] = "";
        auto& r = h.make();
        CHECK_FALSE(r.process_view().threads.value.has_value());
        CHECK(h.logs.empty());
    }
    SECTION("an injected file beats BLASIUS_CONFIG") {
        harness h;
        h.files["/mine.toml"] = "threads = 9\n";
        h.files["/inj.toml"] = "threads = 7\n";
        h.env["BLASIUS_CONFIG"] = "/mine.toml";
        auto& r = h.make();
        REQUIRE(r.set_config_file("/inj.toml").has_value());
        const auto p = r.process_view();
        CHECK(p.threads.value == 7);
        CHECK(p.threads.prov.origin == "/inj.toml:1");
    }
    SECTION("injected text beats an injected file set earlier") {
        harness h;
        h.files["/inj.toml"] = "threads = 7\n";
        auto& r = h.make();
        REQUIRE(r.set_config_file("/inj.toml").has_value());
        REQUIRE(r.set_config_text("threads = 2\n").has_value());
        CHECK(r.process_view().threads.value == 2);
    }
    SECTION("a named file that cannot be read warns and no file is used") {
        harness h;
        h.files[lib_file] = "threads = 3\n";
        h.env["BLASIUS_CONFIG"] = "/missing.toml";
        auto& r = h.make();
        CHECK_FALSE(r.process_view().threads.value.has_value());
        CHECK(h.logged(log_level::warning, "/missing.toml"));
    }
    SECTION("a directory set at configure takes the place of step 2's own") {
        harness h;
        h.config_dir = "/etc/blasius";
        h.files[lib_file] = "threads = 3\n";
        h.files["/etc/blasius/blasius.toml"] = "threads = 4\n";
        const auto p = h.make().process_view();
        CHECK(p.threads.value == 4);
        CHECK(p.threads.prov.origin == "/etc/blasius/blasius.toml:1");
        // One file is read: the other place is not a second try.
        h.files.erase("/etc/blasius/blasius.toml");
        CHECK_FALSE(h.make().process_view().threads.value.has_value());
        CHECK(h.logs.empty());
    }
    SECTION("a file chosen at run time beats the directory set at configure") {
        harness h;
        h.config_dir = "/etc/blasius";
        h.files["/etc/blasius/blasius.toml"] = "threads = 4\n";
        h.files["/mine.toml"] = "threads = 9\n";
        h.files["/inj.toml"] = "threads = 7\n";
        h.env["BLASIUS_CONFIG"] = "/mine.toml";
        CHECK(h.make().process_view().threads.value == 9);
        h.env["BLASIUS_CONFIG"] = "";
        CHECK_FALSE(h.make().process_view().threads.value.has_value());
        h.env.erase("BLASIUS_CONFIG");
        auto& r = h.make();
        REQUIRE(r.set_config_file("/inj.toml").has_value());
        CHECK(r.process_view().threads.value == 7);
    }
    SECTION("a library directory that is unknown or relative skips step 2") {
        harness h;
        h.files["../etc/blasius/blasius.toml"] = "threads = 3\n";
        h.libdir = "";
        auto& r = h.make();
        CHECK_FALSE(r.process_view().threads.value.has_value());
        h.libdir = "lib";
        auto& r2 = h.make();
        CHECK_FALSE(r2.process_view().threads.value.has_value());
    }
}

TEST_CASE("sources are read once, at first use", "[resolver][discovery]") {
    harness h;
    h.env["BLASIUS_THREADS"] = "2";
    auto& r = h.make();
    CHECK_FALSE(r.sources_loaded());
    REQUIRE(r.threads(tier::consumer_default, 1, lib_a).code == status::ok); // requests are not a use
    CHECK_FALSE(r.sources_loaded());
    CHECK(r.process_view().threads.value == 2);
    CHECK(r.sources_loaded());
    h.env["BLASIUS_THREADS"] = "99";
    CHECK(r.process_view().threads.value == 2);
    CHECK(r.set_config_text("threads = 5\n").error() == status::already_resolved);
    CHECK(h.logs.empty());
    CHECK(r.explain().find("ignored: set after first use") != std::string::npos);
}

namespace {
struct cwd_guard {
    std::filesystem::path old = std::filesystem::current_path();
    cwd_guard() = default;
    cwd_guard(const cwd_guard&) = delete;
    cwd_guard& operator=(const cwd_guard&) = delete;
    cwd_guard(cwd_guard&&) = delete;
    cwd_guard& operator=(cwd_guard&&) = delete;
    ~cwd_guard() { std::filesystem::current_path(old); }
};
} // namespace

TEST_CASE("discovery never looks in the current directory", "[resolver][discovery]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("blasius_resolver_cwd_" + std::to_string(::getpid()));
    fs::create_directories(dir / "etc" / "blasius");
    for (const fs::path& p : {dir / "blasius.toml", dir / "etc" / "blasius" / "blasius.toml", dir / "../etc/blasius/blasius.toml"}) {
        std::error_code ec;
        std::ofstream(p) << "threads = 11\ndense.lp64.provider = \"mkl\"\n";
    }
    cwd_guard guard;
    fs::current_path(dir);

    // The real file reader and the real library directory: nothing set, no file used.
    std::vector<std::string> logs;
    resolver_options o;
    o.getenv_fn = [](const char*) -> const char* { return nullptr; };
    o.sink = [&](const log_entry& m) { logs.push_back(m.text); };
    resolver r(std::move(o));
    const auto p = r.process_view();
    CHECK_FALSE(p.threads.value.has_value());
    CHECK(p.threads.prov.src == source::default_search);
    CHECK_FALSE(r.view(surface::dense, width::lp64).provider.stated.has_identity());
    CHECK(logs.empty());

    // Even a library directory of "." would not be taken.
    resolver_options o2;
    o2.getenv_fn = [](const char*) -> const char* { return nullptr; };
    o2.library_dir = [] { return std::string("."); };
    resolver r2(std::move(o2));
    CHECK_FALSE(r2.process_view().threads.value.has_value());

    fs::current_path(guard.old);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("the default environment reader works on the real environment", "[resolver][discovery]") {
    ::setenv("BLASIUS_RESOLVER_TEST_VAR", "yes", 1);
    const char* v = secure_env("BLASIUS_RESOLVER_TEST_VAR");
    REQUIRE(v != nullptr);
    CHECK(std::string(v) == "yes");
    ::unsetenv("BLASIUS_RESOLVER_TEST_VAR");
    CHECK(secure_env("BLASIUS_RESOLVER_TEST_VAR") == nullptr);
}

TEST_CASE("callers: dladdr names the object of an address", "[resolver][caller]") {
    const caller_info here = caller_from_address(reinterpret_cast<const void*>(&caller_from_address));
    CHECK_FALSE(here.object.empty());
    CHECK(caller_from_address(nullptr).empty());
    CHECK((caller_info{"mod", "/m.py"}).describe() == "mod (/m.py)");
    CHECK((caller_info{"libx.so", {}}).describe() == "libx.so");
}

// ---------------------------------------------------------------------------
// Explain

namespace {

std::string read_golden(const std::string& name) {
    std::ifstream in(std::string(BLASIUS_RESOLVER_GOLDEN_DIR) + "/" + name, std::ios::binary);
    REQUIRE(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

/** @brief The `omp=` word explain prints for an OpenMP runtime family. */
std::string_view omp_word(presets::OpenMpFamily family) {
    switch (family) {
        case presets::OpenMpFamily::Gnu: return "gnu";
        case presets::OpenMpFamily::Llvm: return "llvm";
        case presets::OpenMpFamily::Intel: return "intel";
        case presets::OpenMpFamily::None: break;
    }
    return "none";
}

/**
 * @brief `text` with `omp=<from>` replaced by `omp=<to>` on the Shipped baseline's `effective:`
 *        lines only.
 *
 * The golden file states the pthreads Shipped baseline (`omp=none`). An openmp build reports the
 * family it linked, so the test compares against the golden file with that
 * family put in, and BLASIUS_UPDATE_GOLDEN writes the pthreads form back whatever the variant.
 */
std::string with_baseline_omp(const std::string& text, std::string_view from, std::string_view to) {
    const std::string needle = "omp=" + std::string(from) + ",";
    std::string out;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (line.find("effective: shipped-baseline,") != std::string::npos) {
            if (const auto at = line.find(needle); at != std::string::npos) {
                line.replace(at, needle.size(), "omp=" + std::string(to) + ",");
            }
        }
        out += line;
        if (!in.eof()) { out += '\n'; }
    }
    return out;
}

} // namespace

TEST_CASE("explain for a mixed configuration matches the golden file", "[resolver][explain]") {
    harness h;
    h.env["BLASIUS_DENSE_LP64_PROVIDER"] = "scipy-openblas,threading=serial";
    h.env["BLASIUS_DENSE_ALL_PROVIDER"] = "/opt/lib/libx.so";
    h.env["BLASIUS_BLAS_SUFFIX"] = "64_";
    h.env["BLASIUS_THREADS"] = "4";
    h.env["BLASIUS_LOAD"] = "never";
    auto& r = h.make();
    REQUIRE(r.set_config_text("# mixed configuration\n"
                              "dense.provider = \"mkl\"\n"
                              "dense.ilp64.provider = \"openblas,suffix=64_\"\n"
                              "dense.ilp64.baseline = \"netlib\"\n"
                              "dense.lp64.auto_order = [\"mkl\", \"openblas\"]\n"
                              "sparse.provider = \"reference\"\n"
                              "threads = 8\n"
                              "nancheck = \"off\"\n"
                              "preload = [\"named\"]\n"
                              "mystery = 1\n")
                .has_value());
    REQUIRE(r.provider(tier::consumer_default, slot::dense_lp64, word("accelerate"), caller_info{"liblinked.so", {}}).code == status::ok);
    REQUIRE(r.provider(tier::consumer_default, slot::dense_lp64, word("openblas"), caller_info{"libother.so", {}}).code ==
            status::shadowed);
    REQUIRE(r.provider(tier::consumer_default, slot::dense_ilp64, word("netlib"), caller_info{"mypkg", "/site/mypkg/__init__.py"}).code ==
            status::ok);
    REQUIRE(r.row_major(tier::application, row_major::fast, caller_info{"app", {}}).code == status::ok);
    (void)r.resolve(surface::dense, width::lp64);
    REQUIRE(r.provider(tier::consumer_default, slot::dense_lp64, word("aocl"), caller_info{"libLate.so", {}}).code ==
            status::already_resolved);
    REQUIRE(r.set_config_text("threads = 1\n").error() == status::already_resolved);

    const std::string text = r.explain();
    const std::string_view built = omp_word(kShippedBaselineOpenMpFamily);
    if (const char* upd = std::getenv("BLASIUS_UPDATE_GOLDEN"); upd != nullptr && *upd != '\0') {
        std::ofstream(std::string(BLASIUS_RESOLVER_GOLDEN_DIR) + "/explain_mixed.txt", std::ios::binary)
            << with_baseline_omp(text, built, "none");
    }
    INFO("Shipped baseline built with omp=" << built);
    CHECK(text == with_baseline_omp(read_golden("explain_mixed.txt"), "none", built));
}

// ---------------------------------------------------------------------------

TEST_CASE("the process resolver is a usable singleton", "[resolver]") { CHECK(&process_resolver() == &process_resolver()); }

TEST_CASE("auto_order from code takes provider words only", "[resolver]") {
    harness h;
    auto& r = h.make();
    const std::string_view good[] = {"mkl", "openblas"};
    const std::string_view bad_word[] = {"mkl", "a,b"};
    const std::string_view with_auto[] = {"auto"};
    CHECK(r.auto_order(tier::application, slot::dense_all, good, lib_a).code == status::ok);
    CHECK(r.auto_order(tier::application, slot::dense_lp64, bad_word, lib_a).code == status::bad_value);
    CHECK(r.auto_order(tier::application, slot::dense_lp64, with_auto, lib_a).code == status::bad_value);
    CHECK(r.auto_order(tier::application, slot::dense_ilp64, {}, lib_a).code == status::ok); // empty list: no auto
    CHECK(r.view(surface::dense, width::lp64).auto_order == std::vector<std::string>{"mkl", "openblas"});
    CHECK(r.view(surface::dense, width::ilp64).auto_order.empty());
}

TEST_CASE("baseline rejects auto", "[resolver]") {
    harness h;
    auto& r = h.make();
    CHECK(r.baseline(tier::application, slot::dense_lp64, word("auto"), lib_a).code == status::bad_value);
    CHECK(r.baseline(tier::application, slot::dense_lp64, word("openblas"), lib_a).code == status::ok);
}
// NOLINTEND(concurrency-mt-unsafe)
// NOLINTEND(bugprone-unchecked-optional-access)
