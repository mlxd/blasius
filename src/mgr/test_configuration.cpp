// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_configuration.cpp
 * @brief Configuration resolved at first use and on Swap:
 *        each source picks the provider per Slot with matching provenance,
 *        an Application override after resolution Swaps while a Consumer
 *        default does not, `baseline=` serves Gaps, and `load = eager` opens
 *        providers at the first call.
 *
 * Every case uses private tables over a resolver whose environment and
 * files are fakes, so nothing here depends on the real environment.
 * Fixture providers: the Swap fixtures (prefix `fx_`, cblas_ddot returns
 * the tag times the dot product) and the Gap fixtures (`fxa_` lacks
 * cblas_dscal, `fxb_` has it).
 */
// NOLINTBEGIN(bugprone-unchecked-optional-access): test assertions dereference the optional under test; the check does not model Catch2's REQUIRE
#include <catch2/catch_test_macros.hpp>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>

#include "configuration.hpp"
#include "dispatch_table.hpp"
#include "logging.hpp"
#include "sparse_slots.hpp"

using namespace blasius;
namespace cfg = blasius::config;

namespace {

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;
constexpr auto kApp = cfg::tier::application;
constexpr auto kConsumer = cfg::tier::consumer_default;

/** @brief A fake process: environment variables and files the resolver reads. */
struct FakeProcess {
    std::map<std::string, std::string> env;
    std::map<std::string, std::string> files;

    cfg::resolver_options options() {
        cfg::resolver_options o;
        o.getenv_fn = [this](const char* name) -> const char* {
            const auto it = env.find(name);
            return it == env.end() ? nullptr : it->second.c_str();
        };
        o.read_file = [this](const std::string& path, std::string& out) {
            const auto it = files.find(path);
            if (it == files.end()) { return false; }
            out = it->second;
            return true;
        };
        o.library_dir = [] { return std::string{}; };
        return o;
    }
};

std::string swapA() { return SWAP_PROVIDER_A; } // NOLINT(modernize-use-string-view): callers build std::strings from it
std::string swapB() { return SWAP_PROVIDER_B; } // NOLINT(modernize-use-string-view): callers build std::strings from it
std::string fxSpec(const std::string& lib, cfg::IndexWidth w) { return lib + (w == ILP64 ? ",prefix=fx_,suffix=64_" : ",prefix=fx_"); }

/** @brief Resolve `text` as a spec owned by the caller. */
struct Spec {
    explicit Spec(const std::string& text) {
        const auto parsed = provider_spec::parse(text, storage);
        REQUIRE(parsed.has_value());
        spec = *parsed;
    }
    provider_spec spec;
    std::string storage;
};

double ddotOf(DispatchTable& t, cfg::IndexWidth w) {
    const double x[3] = {1, 2, 3};
    const double y[3] = {1, 1, 1};
    const auto l = t.lookup("cblas_ddot", w);
    REQUIRE(l.found());
    if (w == ILP64) { return l.as<double(long long, const double*, long long, const double*, long long)>()(3, x, 1, y, 1); }
    return l.as<double(int, const double*, int, const double*, int)>()(3, x, 1, y, 1);
}

/** @brief Everything wired together over one fake process. */
struct Wired {
    explicit Wired(FakeProcess& p) : resolver(p.options()), dense(resolver), sparse(resolver), conf(resolver, dense, sparse) {}
    cfg::resolver resolver;
    DispatchTable dense;
    sparse::SparseSlots sparse;
    Configuration conf;
};

/** @brief Captures what BLASius logs (std::cerr) while alive. */
class LogCapture {
  public:
    LogCapture() : old_(std::cerr.rdbuf(buf_.rdbuf())) {}
    ~LogCapture() { std::cerr.rdbuf(old_); }
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;
    LogCapture(LogCapture&&) = delete;
    LogCapture& operator=(LogCapture&&) = delete;
    std::string text() const { return buf_.str(); }

  private:
    std::ostringstream buf_;
    std::streambuf* old_;
};

} // namespace

TEST_CASE("Each source picks the provider per Slot, with matching provenance", "[config][first_use]") {
    SECTION("environment only") {
        FakeProcess p;
        p.env["BLASIUS_DENSE_LP64_PROVIDER"] = fxSpec(swapA(), LP64);
        p.env["BLASIUS_DENSE_ILP64_PROVIDER"] = fxSpec(swapB(), ILP64);
        Wired w{p};
        REQUIRE(ddotOf(w.dense, LP64) == 6.0);   // provider A
        REQUIRE(ddotOf(w.dense, ILP64) == 12.0); // provider B
        const auto v = w.resolver.view(cfg::surface::dense, cfg::width::lp64);
        REQUIRE(v.resolved);
        REQUIRE(v.provider.prov.src == cfg::source::env);
        REQUIRE(v.provider.prov.origin == "BLASIUS_DENSE_LP64_PROVIDER");
        REQUIRE(w.dense.slotInfo(LP64).library_path == swapA());
    }

    SECTION("config file only") {
        FakeProcess p;
        p.env["BLASIUS_CONFIG"] = "/site/blasius.toml";
        p.files["/site/blasius.toml"] = "dense.lp64.provider = \"" + fxSpec(swapB(), LP64) + "\"\n";
        Wired w{p};
        REQUIRE(ddotOf(w.dense, LP64) == 12.0);
        const auto v = w.resolver.view(cfg::surface::dense, cfg::width::lp64);
        REQUIRE(v.provider.prov.src == cfg::source::file);
        REQUIRE(v.provider.prov.origin.starts_with("/site/blasius.toml:"));
    }

    SECTION("Consumer default only") {
        FakeProcess p;
        Wired w{p};
        const Spec s{fxSpec(swapA(), LP64)};
        const cfg::caller_info lib{.object = "libconsumer.so", .file = {}};
        REQUIRE(w.conf.provider(kConsumer, cfg::slot::dense_lp64, s.spec, lib).code == status::ok);
        REQUIRE(ddotOf(w.dense, LP64) == 6.0);
        const auto v = w.resolver.view(cfg::surface::dense, cfg::width::lp64);
        REQUIRE(v.provider.prov.src == cfg::source::consumer_default);
        REQUIRE(v.provider.prov.caller == lib);
    }

    SECTION("mixed: env beats the file, the file beats a Consumer default, per Slot") {
        FakeProcess p;
        p.env["BLASIUS_DENSE_LP64_PROVIDER"] = fxSpec(swapA(), LP64);
        p.env["BLASIUS_CONFIG"] = "/c.toml";
        p.files["/c.toml"] =
            "dense.lp64.provider = \"" + fxSpec(swapB(), LP64) + "\"\n" + "dense.ilp64.provider = \"" + fxSpec(swapB(), ILP64) + "\"\n";
        Wired w{p};
        const Spec a64{fxSpec(swapA(), ILP64)};
        REQUIRE(w.conf.provider(kConsumer, cfg::slot::dense_ilp64, a64.spec).code == status::ok);
        REQUIRE(ddotOf(w.dense, LP64) == 6.0);   // env: A
        REQUIRE(ddotOf(w.dense, ILP64) == 12.0); // file: B, over the Consumer default's A
        REQUIRE(w.resolver.view(cfg::surface::dense, cfg::width::lp64).provider.prov.src == cfg::source::env);
        const auto ilp = w.resolver.view(cfg::surface::dense, cfg::width::ilp64).provider.prov;
        REQUIRE(ilp.src == cfg::source::file);
        REQUIRE(ilp.shadowed.size() == 1);
        REQUIRE(ilp.shadowed.front().src == cfg::source::consumer_default);
    }
}

TEST_CASE("An Application override after resolution Swaps; a Consumer default does not", "[config][swap]") {
    FakeProcess p;
    p.env["BLASIUS_DENSE_LP64_PROVIDER"] = fxSpec(swapA(), LP64);
    Wired w{p};
    REQUIRE(ddotOf(w.dense, LP64) == 6.0); // first use resolves the Slot
    const auto swaps = w.dense.slotInfo(LP64).swap_count;

    const Spec b{fxSpec(swapB(), LP64)};
    const cfg::caller_info app{.object = "/usr/bin/app", .file = {}};
    LogCapture log;
    setLogLevel(LogLevel::Info);
    const auto r = w.conf.provider(kApp, cfg::slot::dense_lp64, b.spec, app);
    setLogLevel(LogLevel::Warning);
    REQUIRE(r.code == status::ok);
    REQUIRE(r.swap_attempted);
    REQUIRE(r.swap == Status::Ok);
    REQUIRE(ddotOf(w.dense, LP64) == 12.0);
    REQUIRE(w.dense.slotInfo(LP64).swap_count == swaps + 1);
    const auto prov = w.resolver.view(cfg::surface::dense, cfg::width::lp64).provider.prov;
    REQUIRE(prov.src == cfg::source::application);
    REQUIRE(prov.caller == app);
    // Logged at Info with the caller and the old and new provider.
    const auto text = log.text();
    REQUIRE(text.find("swapped lp64 from '" + swapA() + "' to '" + swapB() + "' (requested by /usr/bin/app)") != std::string::npos);

    SECTION("a later Consumer default returns already_resolved and never Swaps") {
        const Spec a{fxSpec(swapA(), LP64)};
        REQUIRE(w.conf.provider(kConsumer, cfg::slot::dense_lp64, a.spec, {"libother.so", {}}).code == status::already_resolved);
        REQUIRE(ddotOf(w.dense, LP64) == 12.0);
        REQUIRE(w.dense.slotInfo(LP64).swap_count == swaps + 1);
    }

    SECTION("a failed Swap keeps the old provider and the configuration") {
        const Spec bad{"/nonexistent/libno_such_provider.so,prefix=fx_"};
        const auto f = w.conf.provider(kApp, cfg::slot::dense_lp64, bad.spec, app);
        REQUIRE(f.swap_attempted);
        REQUIRE(f.swap == Status::LibraryNotFound);
        REQUIRE(ddotOf(w.dense, LP64) == 12.0);
        REQUIRE(w.resolver.view(cfg::surface::dense, cfg::width::lp64).provider.stated.path == swapB());
    }

    SECTION("an invalid spec is refused before any Swap") {
        provider_spec none{}; // no identity
        const auto f = w.conf.provider(kApp, cfg::slot::dense_lp64, none, app);
        REQUIRE(f.code == status::incomplete_identity);
        REQUIRE_FALSE(f.swap_attempted);
    }

    SECTION("a direct Swap records Application provenance and resolves its Slot") {
        const cfg::ProviderConfig a64{.lib_path = swapA(), .prefix = "fx_", .suffix = "64_", .index_width = ILP64};
        REQUIRE(w.dense.swap(a64, app).has_value());
        const auto v = w.resolver.view(cfg::surface::dense, cfg::width::ilp64);
        REQUIRE(v.resolved);
        REQUIRE(v.provider.prov.src == cfg::source::application);
        REQUIRE(v.provider.prov.caller == app);
        const Spec b64{fxSpec(swapB(), ILP64)};
        REQUIRE(w.conf.provider(kConsumer, cfg::slot::dense_ilp64, b64.spec).code == status::already_resolved);
    }
}

TEST_CASE("An Application override before resolution is just configuration", "[config][swap]") {
    FakeProcess p;
    Wired w{p};
    const Spec a{fxSpec(swapA(), LP64)};
    const auto r = w.conf.provider(kApp, cfg::slot::dense_lp64, a.spec);
    REQUIRE(r.code == status::ok);
    REQUIRE_FALSE(r.swap_attempted);
    REQUIRE_FALSE(w.dense.hasProvider(LP64)); // nothing loads until first use
    REQUIRE(ddotOf(w.dense, LP64) == 6.0);
}

TEST_CASE("baseline= serves the Gaps of its Slot", "[config][gap]") {
    FakeProcess p;
    p.env["BLASIUS_DENSE_LP64_PROVIDER"] = std::string{GAP_ACTIVE_LIB} + ",prefix=fxa_";
    p.env["BLASIUS_DENSE_LP64_BASELINE"] = std::string{GAP_BASELINE_LIB} + ",prefix=fxb_";
    Wired w{p};
    REQUIRE(w.dense.lookup("cblas_dscal", LP64).found()); // a Gap of the Active provider
    const auto route = w.dense.routeOf("cblas_dscal", LP64);
    REQUIRE(route.has_value());
    REQUIRE(route->route == Route::GapBaseline);
    REQUIRE(route->provider == GAP_BASELINE_LIB);
}

TEST_CASE("load = eager opens the Active and Baseline providers of every configured Slot at first call", "[config][eager]") {
    FakeProcess p;
    p.env["BLASIUS_DENSE_LP64_PROVIDER"] = std::string{GAP_ACTIVE_LIB} + ",prefix=fxa_";
    p.env["BLASIUS_DENSE_LP64_BASELINE"] = std::string{GAP_BASELINE_LIB} + ",prefix=fxb_";

    SECTION("eager") {
        p.env["BLASIUS_LOAD"] = "eager";
        Wired w{p};
        const auto before = detail::libraryOpenCount();
        REQUIRE_FALSE(w.dense.hasProvider(LP64)); // never at construction
        REQUIRE(detail::libraryOpenCount() == before);
        // The first call is a native routine: lazily it would open one library.
        REQUIRE(w.dense.lookup("cblas_ddot", LP64).found());
        REQUIRE(detail::libraryOpenCount() == before + 2); // Active and Baseline
        REQUIRE_FALSE(w.dense.hasProvider(ILP64));         // not configured: left alone
    }

    SECTION("lazy (the default)") {
        Wired w{p};
        const auto before = detail::libraryOpenCount();
        REQUIRE(w.dense.lookup("cblas_ddot", LP64).found());
        REQUIRE(detail::libraryOpenCount() == before + 1); // the Active provider only
        REQUIRE(w.dense.lookup("cblas_dscal", LP64).found());
        REQUIRE(detail::libraryOpenCount() == before + 2); // the Baseline at its first Gap
    }

    SECTION("an eager provider that cannot load falls back as lazy would") {
        p.env["BLASIUS_LOAD"] = "eager";
        p.env["BLASIUS_DENSE_ILP64_PROVIDER"] = "/nonexistent/libno_such_provider.so";
        Wired w{p};
        LogCapture log;
        REQUIRE(w.dense.lookup("cblas_ddot", LP64).found());
        REQUIRE(log.text().find("dense.ilp64.provider = '/nonexistent/libno_such_provider.so'") != std::string::npos);
    }
}

TEST_CASE("Process-wide fields come from the resolved configuration", "[config][first_use]") {
    FakeProcess p;
    p.env["BLASIUS_ON_MISSING"] = "abort";
    p.env["BLASIUS_DENSE_LP64_PROVIDER"] = std::string{GAP_ACTIVE_LIB} + ",prefix=fxa_";
    Wired w{p};
    REQUIRE(w.dense.lookup("cblas_ddot", LP64).found());
    REQUIRE(w.dense.onMissing() == OnMissing::Abort);
    REQUIRE_FALSE(w.dense.lookup("cblas_dscal", LP64).found()); // abort: no fallback

    // An Application override after resolution applies from then on.
    REQUIRE(w.conf.onMissing(kApp, cfg::on_missing::baseline).post_resolution);
    REQUIRE(w.dense.onMissing() == OnMissing::Baseline);
    // A late Consumer default does not.
    REQUIRE(w.conf.onMissing(kConsumer, cfg::on_missing::abort).code == status::already_resolved);
    REQUIRE(w.dense.onMissing() == OnMissing::Baseline);
}

TEST_CASE("fortran.unserved applies at first use, and an Application override from then on", "[config][first_use]") {
    using choice = cfg::fortran_unserved;
    FakeProcess p;
    p.env["BLASIUS_DENSE_LP64_PROVIDER"] = std::string{GAP_ACTIVE_LIB} + ",prefix=fxa_";
    p.env["BLASIUS_FORTRAN_UNSERVED"] = "abort";
    Wired w{p};
    CHECK(w.dense.fortranUnserved() == choice::info); // nothing has read the configuration
    REQUIRE(w.dense.lookup("cblas_ddot", LP64).found());
    CHECK(w.dense.fortranUnserved() == choice::abort);

    REQUIRE(w.conf.fortranUnserved(kApp, choice::info).post_resolution);
    CHECK(w.dense.fortranUnserved() == choice::info);
    CHECK(w.dense.onMissing() == OnMissing::Baseline);
    CHECK(w.conf.fortranUnserved(kConsumer, choice::abort).code == status::already_resolved);
    CHECK(w.dense.fortranUnserved() == choice::info);
}

TEST_CASE("Sparse takes on_missing until sparse.on_missing is set, before and after resolution", "[config][first_use][sparse]") {
    using choice = cfg::sparse_on_missing;
    FakeProcess p;
    p.env["BLASIUS_ON_MISSING"] = "abort";
    Wired w{p};
    REQUIRE(w.sparse.active(LP64) != nullptr); // the first use
    CHECK(w.sparse.onMissing() == choice::abort);
    CHECK(w.sparse.onMissingText() == "on_missing=abort");

    REQUIRE(w.conf.onMissing(kApp, cfg::on_missing::baseline).post_resolution);
    CHECK(w.sparse.onMissing() == choice::baseline);
    REQUIRE(w.conf.sparseOnMissing(kApp, choice::status).post_resolution);
    CHECK(w.sparse.onMissing() == choice::status);
    CHECK(w.sparse.onMissingText() == "sparse.on_missing=status");
    CHECK(w.dense.onMissing() == OnMissing::Baseline);

    // on_missing no longer reaches sparse, and a late Consumer default reaches nothing.
    REQUIRE(w.conf.onMissing(kApp, cfg::on_missing::abort).code == status::ok);
    CHECK(w.sparse.onMissing() == choice::status);
    CHECK(w.dense.onMissing() == OnMissing::Abort);
    CHECK(w.conf.sparseOnMissing(kConsumer, choice::baseline).code == status::already_resolved);
    CHECK(w.sparse.onMissing() == choice::status);
}

TEST_CASE("An eager load of a sparse Slot that may not fall back reports it and serves nothing", "[config][eager][sparse]") {
    FakeProcess p;
    p.env["BLASIUS_SPARSE_LP64_PROVIDER"] = "no_such_provider";
    p.env["BLASIUS_SPARSE_ON_MISSING"] = "status";
    p.env["BLASIUS_LOAD"] = "eager";
    Wired w{p};
    LogCapture log;
    CHECK(w.sparse.active(LP64) == nullptr);
    CHECK(w.sparse.active(ILP64) != nullptr); // nothing is configured there
    CHECK(log.text().find("load = eager: sparse.lp64 did not open as configured") != std::string::npos);
    const auto loads = w.conf.load({cfg::slot::sparse_lp64});
    REQUIRE(loads.size() == 1);
    CHECK(loads[0].status == Status::NoProvider);
}
// NOLINTEND(bugprone-unchecked-optional-access)
