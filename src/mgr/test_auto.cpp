// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_auto.cpp
 * @brief `provider = auto`, the Best-available search (ADR 0007),
 *        end to end.
 *
 * - Each word of the effective `auto_order` goes through the discovery
 *   and prepare a named word gets. A word that finds nothing, fails to
 *   load, is refused at prepare (a second LLVM-family OpenMP runtime) or was
 *   loaded elsewhere with exports that collide with global scope is
 *   skipped with an Info; the first that publishes wins (Info, and the
 *   Slot's introspection). The list ends at the Baseline provider.
 * - Widths resolve independently; an empty `auto_order` (as
 *   `-DBLASIUS_AUTO_ORDER=` gives) is the Baseline provider; a run-time
 *   `auto_order` beats the build's.
 * - `provider = auto` as an Application override after resolution is a
 *   Swap; sparse takes no part and stays on the reference provider.
 * - Opt-in real run ([real]): on this machine `auto` lands on the first
 *   word of its row that has a library here. Skips when none has.
 *
 * A fake filesystem holds copies of the plain-names fixture standing in
 * for libmkl_rt and libflame, as in test_one_word.cpp. ctest runs every
 * case in its own process (some map libraries on purpose).
 */
// NOLINTBEGIN(bugprone-unchecked-optional-access): test assertions dereference the optional under test; the check does not model Catch2's REQUIRE
// NOLINTBEGIN(concurrency-mt-unsafe): the test sets and reads the process environment on the Catch2 thread, before the code under test reads it
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cstdlib>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "blasius/blasius.h"
#include "blasius/blasius_runtime.h"
#include "configuration.hpp"
#include "dispatch_table.hpp"
#include "logging.hpp"
#include "registry.hpp"
#include "sparse_slots.hpp"

#ifdef __ELF__
#include <elf.h>
#endif

using namespace blasius;
namespace cfg = blasius::config;
namespace fs = std::filesystem;

#ifndef PLAIN_PROVIDER_LIB
#error "PLAIN_PROVIDER_LIB must name the plain-names fixture library"
#endif

namespace {

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;

#ifdef BLASIUS_TEST_EMBEDDED_BASELINE
constexpr bool kEmbedded = true;
#else
constexpr bool kEmbedded = false;
#endif

bool isBaselineName(const std::string& provider_name, cfg::IndexWidth width) {
    if (kEmbedded) { return provider_name == "shipped-baseline"; }
    return provider_name.starts_with(width == ILP64 ? "libblasius_openblas_ilp64" : "libblasius_openblas_lp64");
}

/** @brief The file suffix of the fixture libraries. */
#ifdef __APPLE__
const std::string kSharedSuffix = ".dylib";
#else
const std::string kSharedSuffix = ".so";
#endif

// Where the fake filesystem keeps each stand-in.
const std::string kAoclLp64 = "opt/AMD/aocl/aocl-linux-gcc-5.3.0/gcc/MT/lib_LP64/libflame.so";
const std::string kMkl = "mklroot/lib/libmkl_rt.so.3";

/** @brief An empty fake filesystem root for one case. */
fs::path freshRoot(const std::string& name) {
    const auto root = fs::path{BLASIUS_TEST_TMP_DIR} / "auto" / name;
    fs::remove_all(root);
    fs::create_directories(root);
    return root;
}

/** @brief Puts the plain-names fixture at `root/rel`, standing in for a vendor library. */
std::string plantFixture(const fs::path& root, const std::string& rel) {
    const auto to = root / rel;
    fs::create_directories(to.parent_path());
    fs::copy_file(PLAIN_PROVIDER_LIB, to, fs::copy_options::overwrite_existing);
    return to.string();
}

/** @brief A file at `root/rel` that is not a shared object: found, but fails to load. */
std::string plantBroken(const fs::path& root, const std::string& rel) {
    const auto to = root / rel;
    fs::create_directories(to.parent_path());
    std::ofstream{to} << "not a shared object\n";
    return to.string();
}

/** @brief A fake environment: `values`, nothing else. */
std::function<const char*(const char*)> fakeEnv(std::map<std::string, std::string> values) {
    auto v = std::make_shared<std::map<std::string, std::string>>(std::move(values));
    return [v](const char* n) -> const char* {
        const auto it = v->find(n);
        return it == v->end() ? nullptr : it->second.c_str();
    };
}

/**
 * @brief Resolver options over only `env` and no config file, with the build's
 *        `-DBLASIUS_AUTO_ORDER` as `build_order` (none: the table).
 */
cfg::resolver_options optionsWith(const std::map<std::string, std::string>& env,
                                  std::optional<std::string_view> build_order = std::nullopt) {
    cfg::resolver_options opts;
    opts.getenv_fn = fakeEnv(env);
    opts.read_file = [](const std::string&, std::string&) { return false; };
    opts.library_dir = [] { return std::string{}; };
    opts.build_auto_order = build_order;
    return opts;
}

/**
 * @brief Discovery in `root` only (no loader search: a fake filesystem's finds nothing), laid out as a
 *        Linux x86_64 machine's whatever the tests run on: aocl and mkl are both offered there.
 */
providers::DiscoveryContext fakeDiscovery(const fs::path& root) {
    providers::DiscoveryContext ctx;
    ctx.platform = presets::Platform::LinuxX8664;
    ctx.root = root;
    ctx.loader = false;
    ctx.binding = [](std::string_view, cfg::IndexWidth) { return std::optional<std::string>{}; };
    return ctx; // env left empty: the resolver's fake env
}

std::unique_ptr<DispatchTable> tableWith(const std::map<std::string, std::string>& env, const fs::path& root,
                                         std::optional<std::string_view> build_order = std::nullopt) {
    auto table = std::make_unique<DispatchTable>(optionsWith(env, build_order));
    table->setDiscovery(fakeDiscovery(root));
    return table;
}

/** @brief Captures what BLASius logs (std::cerr) for one scope. */
class LogCapture {
  public:
    LogCapture() : old_(std::cerr.rdbuf(text_.rdbuf())) {}
    ~LogCapture() { std::cerr.rdbuf(old_); }
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;
    LogCapture(LogCapture&&) = delete;
    LogCapture& operator=(LogCapture&&) = delete;
    [[nodiscard]] std::string str() const { return text_.str(); }

  private:
    std::ostringstream text_;
    std::streambuf* old_;
};

bool has(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }

/**
 * @brief Whether `text` holds a Warning other than the plain fixture's own (it serves no LAPACKE,
 *        so every LAPACKE routine is a Gap).
 */
bool warns(const std::string& text) {
    std::istringstream lines{text};
    for (std::string line; std::getline(lines, line);) {
        if (line.starts_with("blasius[warning]") && !has(line, "serves no LAPACKE")) { return true; }
    }
    return false;
}

const double kX[3] = {1, 2, 3};
const double kY[3] = {4, 5, 6}; // x . y = 32

/** @brief cblas_ddot through the Slot: 320 from the plain fixture (10 x), 32 from a baseline. */
double ddotOf(DispatchTable& t, cfg::IndexWidth w) {
    const auto l = t.lookup("cblas_ddot", w);
    REQUIRE(l.found());
    if (w == ILP64) { return l.as<double(long long, const double*, long long, const double*, long long)>()(3, kX, 1, kY, 1); }
    return l.as<double(int, const double*, int, const double*, int)>()(3, kX, 1, kY, 1);
}

provider_spec word(const char* w) {
    provider_spec s;
    s.name = w;
    return s;
}

} // namespace

TEST_CASE("auto: when the first word cannot load the second wins, and Info logs both", "[auto]") {
    const auto root = freshRoot("second-wins");
    plantBroken(root, kAoclLp64);
    const auto mkl = plantFixture(root, kMkl);
    auto table = tableWith(
        {
            {"BLASIUS_DENSE_LP64_PROVIDER",   "auto"                     },
            {"BLASIUS_DENSE_LP64_AUTO_ORDER", "aocl,mkl"                 },
            {"MKLROOT",                       (root / "mklroot").string()},
    },
        root);
    setLogLevel(LogLevel::Info);
    LogCapture log;
    REQUIRE(table->loadDefaultProvider(LP64).has_value());
    setLogLevel(LogLevel::Warning);

    const auto info = table->slotInfo(LP64);
    CHECK(info.library_path == mkl);
    CHECK(info.provider_name == "libmkl_rt.so.3");
    CHECK(ddotOf(*table, LP64) == 320.0);
    const auto text = log.str();
    INFO(text);
    CHECK(has(text,
              "blasius[info]: dense.lp64.provider = auto (env BLASIUS_DENSE_LP64_PROVIDER): Best-available search over "
              "auto_order 'aocl,mkl' (env BLASIUS_DENSE_LP64_AUTO_ORDER)"));
    CHECK(has(text, "blasius[info]: dense.lp64.provider = auto: skipping 'aocl' (open: library not found"));
    CHECK(has(text, "blasius[info]: dense.lp64.provider = auto: 'mkl' won (lp64 on '" + mkl + "')"));
    CHECK_FALSE(warns(text));
}

TEST_CASE("auto: a word that finds nothing is skipped with where it looked", "[auto]") {
    const auto root = freshRoot("not-found");
    const auto mkl = plantFixture(root, kMkl);
    auto table = tableWith(
        {
            {"BLASIUS_DENSE_LP64_PROVIDER",   "auto"                     },
            {"BLASIUS_DENSE_LP64_AUTO_ORDER", "aocl,mkl"                 },
            {"MKLROOT",                       (root / "mklroot").string()},
    },
        root);
    setLogLevel(LogLevel::Info);
    LogCapture log;
    REQUIRE(table->loadDefaultProvider(LP64).has_value());
    setLogLevel(LogLevel::Warning);
    CHECK(table->slotInfo(LP64).library_path == mkl);
    CHECK(has(log.str(), "dense.lp64.provider = auto: skipping 'aocl' (not found: searched $AOCL_ROOT (unset)"));
}

TEST_CASE("auto: `preload` in auto_order goes through the preload source and is skipped when it yields nothing", "[auto][preload]") {
    // The compiled-in table never holds `preload`; a run-time order may, and
    // then it is tried as a named `preload` is.
    const auto root = freshRoot("preload-word");
    const auto mkl = plantFixture(root, kMkl);
    auto table = tableWith(
        {
            {"BLASIUS_DENSE_LP64_PROVIDER",   "auto"                     },
            {"BLASIUS_DENSE_LP64_AUTO_ORDER", "preload,mkl"              },
            {"MKLROOT",                       (root / "mklroot").string()},
    },
        root);
    setLogLevel(LogLevel::Info);
    LogCapture log;
    REQUIRE(table->loadDefaultProvider(LP64).has_value());
    setLogLevel(LogLevel::Warning);
    CHECK(table->slotInfo(LP64).library_path == mkl);
    const auto text = log.str();
    INFO(text);
    CHECK(has(text, "dense.lp64.provider = auto: skipping 'preload' ("));
    CHECK(has(text, "'mkl' won"));
    CHECK_FALSE(warns(text));
}

TEST_CASE("auto: keys written on auto reach every word it tries", "[auto][keys]") {
    const std::string mt = "opt/AMD/aocl/aocl-linux-gcc-5.3.0/gcc/MT/lib_LP64/libflame.so";
    const std::string st = "opt/AMD/aocl/aocl-linux-gcc-5.3.0/gcc/ST/lib_LP64/libflame.so";

    SECTION("threading=serial picks the serial variant; unset picks the threaded one") {
        const auto root = freshRoot("keys-threading");
        const auto threaded = plantFixture(root, mt);
        const auto serial = plantFixture(root, st);
        auto plain = tableWith(
            {
                {"BLASIUS_DENSE_LP64_PROVIDER",   "auto"},
                {"BLASIUS_DENSE_LP64_AUTO_ORDER", "aocl"},
        },
            root);
        auto ser = tableWith(
            {
                {"BLASIUS_DENSE_LP64_PROVIDER",   "auto,threading=serial"},
                {"BLASIUS_DENSE_LP64_AUTO_ORDER", "aocl"                 },
        },
            root);
        setLogLevel(LogLevel::Info);
        LogCapture log;
        REQUIRE(plain->loadDefaultProvider(LP64).has_value());
        REQUIRE(ser->loadDefaultProvider(LP64).has_value());
        setLogLevel(LogLevel::Warning);
        CHECK(plain->slotInfo(LP64).library_path == threaded);
        CHECK(ser->slotInfo(LP64).library_path == serial);
        const auto text = log.str();
        INFO(text);
        CHECK(has(text, "dense.lp64.provider = auto,threading=serial (env BLASIUS_DENSE_LP64_PROVIDER): Best-available search"));
        CHECK(has(text, "dense.lp64.provider = auto,threading=serial: 'aocl' won (lp64 on '" + serial + "')"));
        // Provenance and explain show the keys as written on auto.
        const auto r = ser->resolver().report(cfg::field::provider, cfg::surface::dense, cfg::width::lp64);
        CHECK(r.value == "auto,threading=serial");
        CHECK(r.prov.src == cfg::source::env);
        CHECK(has(ser->resolver().explain(), "  provider = auto,threading=serial\n    source: env at BLASIUS_DENSE_LP64_PROVIDER\n"));
    }
    SECTION("a word that cannot honour a key is skipped and the next word wins") {
        // Only aocl's threaded tree is here, so aocl cannot be serial; mkl
        // has one file for both and takes it.
        const auto root = freshRoot("keys-skip");
        plantFixture(root, mt);
        const auto mkl = plantFixture(root, kMkl);
        auto table = tableWith(
            {
                {"BLASIUS_DENSE_LP64_PROVIDER",   "auto,threading=serial"    },
                {"BLASIUS_DENSE_LP64_AUTO_ORDER", "aocl,mkl"                 },
                {"MKLROOT",                       (root / "mklroot").string()},
        },
            root);
        setLogLevel(LogLevel::Info);
        LogCapture log;
        REQUIRE(table->loadDefaultProvider(LP64).has_value());
        setLogLevel(LogLevel::Warning);
        CHECK(table->slotInfo(LP64).library_path == mkl);
        const auto text = log.str();
        INFO(text);
        CHECK(has(text, "dense.lp64.provider = auto,threading=serial: skipping 'aocl' (not found: searched "));
        CHECK(has(text, "/gcc/ST"));
        CHECK(has(text, "dense.lp64.provider = auto,threading=serial: 'mkl' won"));
        CHECK_FALSE(warns(text));
    }
    SECTION("binding=static_link: no word is registered, so the Baseline provider") {
        const auto root = freshRoot("keys-binding");
        plantFixture(root, mt);
        plantFixture(root, kMkl);
        auto table = tableWith(
            {
                {"BLASIUS_DENSE_LP64_PROVIDER",   "auto,binding=static_link" },
                {"BLASIUS_DENSE_LP64_AUTO_ORDER", "aocl,mkl"                 },
                {"MKLROOT",                       (root / "mklroot").string()},
        },
            root);
        setLogLevel(LogLevel::Info);
        LogCapture log;
        REQUIRE(table->loadDefaultProvider(LP64).has_value());
        setLogLevel(LogLevel::Warning);
        CHECK(isBaselineName(table->slotInfo(LP64).provider_name, LP64));
        const auto text = log.str();
        INFO(text);
        CHECK(has(text, "skipping 'aocl' (not found: no provider is registered under that name (binding=static_link))"));
        CHECK(has(text, "skipping 'mkl' (not found: no provider is registered under that name (binding=static_link))"));
    }
    SECTION("a Swap to auto with keys carries them too") {
        const auto root = freshRoot("keys-swap");
        plantFixture(root, mt);
        const auto serial = plantFixture(root, st);
        cfg::resolver resolver{
            optionsWith({{"BLASIUS_DENSE_LP64_AUTO_ORDER", "aocl"}}
            )
        };
        DispatchTable dense{resolver};
        dense.setDiscovery(fakeDiscovery(root));
        sparse::SparseSlots sparse{resolver};
        Configuration conf{resolver, dense, sparse};
        REQUIRE(dense.loadDefaultProvider(LP64).has_value());
        provider_spec spec = word("auto");
        spec.threading = blasius::threading::serial;
        const auto r = conf.provider(cfg::tier::application, cfg::slot::dense_lp64, spec);
        CHECK(r.swap == Status::Ok);
        CHECK(dense.slotInfo(LP64).library_path == serial);
        CHECK(resolver.report(cfg::field::provider, cfg::surface::dense, cfg::width::lp64).value == "auto,threading=serial");
    }
}

TEST_CASE("auto: identity keys stay rejected on auto", "[auto][keys]") {
    cfg::resolver resolver{
        optionsWith({{"BLASIUS_DENSE_LP64_PROVIDER", "auto,path=/opt/lib/libfoo.so"}}
        )
    };
    // Env: the spec is rejected and dropped, so nothing is stated.
    const auto v = resolver.view(cfg::surface::dense, cfg::width::lp64);
    CHECK(v.provider.from_default_search);
    REQUIRE_FALSE(v.provider.prov.shadowed.empty());
    CHECK(v.provider.prov.shadowed.front().why == cfg::shadowed_request::reason::rejected);
    // Code: `auto` with a path or a lib is two identities.
    provider_spec with_path = word("auto");
    with_path.path = "/opt/lib/libfoo.so";
    provider_spec with_lib = word("auto");
    with_lib.lib = "libfoo.so";
    for (const auto& spec : {with_path, with_lib}) {
        CHECK(resolver.provider(cfg::tier::application, cfg::slot::dense_lp64, spec).code == status::bad_value);
        CHECK(resolver.provider(cfg::tier::application, cfg::slot::dense_all, spec).code == status::bad_value);
    }
}

TEST_CASE("auto: name-decoration keys are refused before and after resolution", "[auto][keys]") {
    // Each word auto tries carries its own decoration.
    const std::pair<const char*, std::string_view provider_spec::*> keys[] = {
        {"prefix",         &provider_spec::prefix        },
        {"suffix",         &provider_spec::suffix        },
        {"fortran_prefix", &provider_spec::fortran_prefix},
        {"fortran_suffix", &provider_spec::fortran_suffix},
    };
    for (const auto& [key, member] : keys) {
        INFO(key);
        const auto root = freshRoot(std::string("decoration-") + key);
        const auto aocl = plantFixture(root, kAoclLp64);
        cfg::resolver resolver{
            optionsWith({{"BLASIUS_DENSE_LP64_PROVIDER", std::string("auto,") + key + "=64_"}, {"BLASIUS_DENSE_LP64_AUTO_ORDER", "aocl"}}
            )
        };
        DispatchTable dense{resolver};
        dense.setDiscovery(fakeDiscovery(root));
        sparse::SparseSlots sparse{resolver};
        Configuration conf{resolver, dense, sparse};
        // Env: the spec is rejected and dropped, so the Slot takes its default.
        CHECK(resolver.view(cfg::surface::dense, cfg::width::lp64).provider.from_default_search);
        REQUIRE(dense.loadDefaultProvider(LP64).has_value());
        const auto before = dense.slotInfo(LP64);
        const auto report = resolver.report(cfg::field::provider, cfg::surface::dense, cfg::width::lp64).value;

        // After resolution: a Swap to auto with the key is refused before any
        // search, and the Slot keeps what it had.
        provider_spec spec = word("auto");
        spec.*member = "64_";
        const auto r = conf.provider(cfg::tier::application, cfg::slot::dense_lp64, spec);
        CHECK(r.code == status::bad_value);
        CHECK_FALSE(r.swap_attempted);
        const auto after = dense.slotInfo(LP64);
        CHECK(after.library_path == before.library_path);
        CHECK(after.swap_count == before.swap_count);
        CHECK(resolver.report(cfg::field::provider, cfg::surface::dense, cfg::width::lp64).value == report);

        // The same Swap without the key goes ahead and lands on aocl.
        const auto ok = conf.provider(cfg::tier::application, cfg::slot::dense_lp64, word("auto"));
        CHECK(ok.swap == Status::Ok);
        CHECK(dense.slotInfo(LP64).library_path == aocl);
    }
}

TEST_CASE("auto: when every word fails the Slot lands on the Baseline provider", "[auto]") {
    const auto root = freshRoot("both-fail");
    plantBroken(root, kAoclLp64);
    plantBroken(root, kMkl);
    auto table = tableWith(
        {
            {"BLASIUS_DENSE_LP64_PROVIDER",   "auto"                     },
            {"BLASIUS_DENSE_LP64_AUTO_ORDER", "aocl,mkl"                 },
            {"MKLROOT",                       (root / "mklroot").string()},
    },
        root);
    setLogLevel(LogLevel::Info);
    LogCapture log;
    REQUIRE(table->loadDefaultProvider(LP64).has_value());
    setLogLevel(LogLevel::Warning);
    CHECK(isBaselineName(table->slotInfo(LP64).provider_name, LP64));
    CHECK(ddotOf(*table, LP64) == 32.0);
    const auto text = log.str();
    INFO(text);
    CHECK(has(text, "skipping 'aocl'"));
    CHECK(has(text, "skipping 'mkl'"));
    CHECK(has(text, "dense.lp64.provider = auto: no word of 'aocl,mkl' could be used; using the Baseline provider"));
    CHECK_FALSE(warns(text)); // the list ends at the Baseline provider: not a failure
}

TEST_CASE("auto: widths resolve independently", "[auto]") {
    // aocl's LP64 and ILP64 libraries live in different directories; only
    // the LP64 one is here, so ILP64 ends at the Baseline provider.
    const auto root = freshRoot("widths");
    const auto aocl = plantFixture(root, kAoclLp64);
    auto table = tableWith(
        {
            {"BLASIUS_DENSE_PROVIDER",   "auto"},
            {"BLASIUS_DENSE_AUTO_ORDER", "aocl"},
    },
        root);
    REQUIRE(table->loadDefaultProvider(LP64).has_value());
    REQUIRE(table->loadDefaultProvider(ILP64).has_value());
    CHECK(table->slotInfo(LP64).library_path == aocl);
    CHECK(isBaselineName(table->slotInfo(ILP64).provider_name, ILP64));
    CHECK(ddotOf(*table, LP64) == 320.0);
    CHECK(ddotOf(*table, ILP64) == 32.0);

    // And each width follows its own auto_order.
    const auto root2 = freshRoot("widths-order");
    const auto mkl = plantFixture(root2, kMkl);
    auto t2 = tableWith(
        {
            {"BLASIUS_DENSE_PROVIDER",         "auto"                      },
            {"BLASIUS_DENSE_LP64_AUTO_ORDER",  "mkl"                       },
            {"BLASIUS_DENSE_ILP64_AUTO_ORDER", "aocl"                      },
            {"MKLROOT",                        (root2 / "mklroot").string()},
    },
        root2);
    REQUIRE(t2->loadDefaultProvider(LP64).has_value());
    REQUIRE(t2->loadDefaultProvider(ILP64).has_value());
    CHECK(t2->slotInfo(LP64).library_path == mkl);
    CHECK(isBaselineName(t2->slotInfo(ILP64).provider_name, ILP64));
}

TEST_CASE("auto: the build's order, an empty one, and a run-time auto_order that beats both", "[auto][order]") {
    const auto root = freshRoot("order");
    const auto mkl = plantFixture(root, kMkl);
    const auto aocl = plantFixture(root, kAoclLp64);
    const std::map<std::string, std::string> env{
        {"BLASIUS_DENSE_LP64_PROVIDER", "auto"                     },
        {"MKLROOT",                     (root / "mklroot").string()},
    };

    SECTION("-DBLASIUS_AUTO_ORDER=mkl replaces the table: source auto") {
        auto table = tableWith(env, root, "mkl");
        REQUIRE(table->loadDefaultProvider(LP64).has_value());
        CHECK(table->slotInfo(LP64).library_path == mkl);
        const auto r = table->resolver().report(cfg::field::auto_order, cfg::surface::dense, cfg::width::lp64);
        CHECK(r.value == "mkl");
        CHECK(r.prov.src == cfg::source::auto_);
        CHECK(has(table->resolver().explain(), "  auto_order = mkl\n    source: auto\n"));
    }
    SECTION("-DBLASIUS_AUTO_ORDER= (empty): auto is the Baseline provider") {
        auto table = tableWith(env, root, "");
        setLogLevel(LogLevel::Info);
        LogCapture log;
        REQUIRE(table->loadDefaultProvider(LP64).has_value());
        setLogLevel(LogLevel::Warning);
        CHECK(isBaselineName(table->slotInfo(LP64).provider_name, LP64));
        CHECK(has(log.str(), "dense.lp64.provider = auto: auto_order is empty; using the Baseline provider"));
        CHECK(has(table->resolver().explain(), "  auto_order = (empty)\n    source: auto\n"));
    }
    SECTION("a run-time auto_order beats the build's: source env") {
        auto with_env = env;
        with_env["BLASIUS_DENSE_LP64_AUTO_ORDER"] = "aocl";
        auto table = tableWith(with_env, root, "mkl");
        REQUIRE(table->loadDefaultProvider(LP64).has_value());
        CHECK(table->slotInfo(LP64).library_path == aocl);
        const auto r = table->resolver().report(cfg::field::auto_order, cfg::surface::dense, cfg::width::lp64);
        CHECK(r.value == "aocl");
        CHECK(r.prov.src == cfg::source::env);
        CHECK(has(table->resolver().explain(), "  auto_order = aocl\n    source: env at BLASIUS_DENSE_LP64_AUTO_ORDER\n"));
    }
    SECTION("an empty run-time auto_order beats a non-empty build order") {
        auto table = tableWith(env, root, "mkl");
        REQUIRE(table->resolver().auto_order(cfg::tier::application, cfg::slot::dense_lp64, {}).code == status::ok);
        REQUIRE(table->loadDefaultProvider(LP64).has_value());
        CHECK(isBaselineName(table->slotInfo(LP64).provider_name, LP64));
        CHECK(table->resolver().report(cfg::field::auto_order, cfg::surface::dense, cfg::width::lp64).prov.src == cfg::source::application);
    }
}

TEST_CASE("auto: this build's -DBLASIUS_AUTO_ORDER reaches dispatch", "[auto][order][build_order]") {
    // For a build configured with -DBLASIUS_AUTO_ORDER (empty, or starting with
    // mkl or aocl), as the clang presets are; the table cases above cover the rest.
    const auto build = cfg::build_auto_order();
    if (!build) { SKIP("configured without -DBLASIUS_AUTO_ORDER: the compiled-in table holds"); }
    const auto root = freshRoot("build-order");
    const auto mkl = plantFixture(root, kMkl);
    const auto aocl = plantFixture(root, kAoclLp64);
    auto table = tableWith(
        {
            {"BLASIUS_DENSE_LP64_PROVIDER", "auto"                     },
            {"MKLROOT",                     (root / "mklroot").string()},
    },
        root, build);
    REQUIRE(table->loadDefaultProvider(LP64).has_value());
    const auto info = table->slotInfo(LP64);
    const auto first = build->substr(0, build->find(','));
    if (build->empty()) {
        CHECK(isBaselineName(info.provider_name, LP64));
    } else if (first == "mkl" || first == "aocl") {
        CHECK(info.library_path == (first == "mkl" ? mkl : aocl));
    } else {
        SKIP("this build's order starts with '" << first << "', which the fake filesystem does not hold");
    }
    CHECK(table->resolver().report(cfg::field::auto_order, cfg::surface::dense, cfg::width::lp64).prov.src == cfg::source::auto_);
}

TEST_CASE("auto: a candidate refused at prepare (a second OpenMP runtime) is skipped", "[auto][refusal]") {
    // A Consumer's LLVM-family runtime has started, so `mkl`, whose fixture is
    // served by a different copy of one, is refused at prepare; `aocl` (no runtime) is next and wins.
    const auto root = freshRoot("refusal");
    void* own = dlopen(OMP_RT_A_LIB, RTLD_NOW | RTLD_LOCAL);
    REQUIRE(own != nullptr);
    reinterpret_cast<void (*)()>(dlsym(own, "__kmpc_fork_call"))(); // the Consumer's first parallel region
    const auto mkl_fixture = root / kMkl;
    fs::create_directories(mkl_fixture.parent_path());
    fs::copy_file(OMP_PROVIDER_B_LIB, mkl_fixture, fs::copy_options::overwrite_existing);
    const auto aocl = plantFixture(root, kAoclLp64);
    auto table = tableWith(
        {
            {"BLASIUS_DENSE_LP64_PROVIDER",   "auto"                     },
            {"BLASIUS_DENSE_LP64_AUTO_ORDER", "mkl,aocl"                 },
            {"MKLROOT",                       (root / "mklroot").string()},
    },
        root);
    setLogLevel(LogLevel::Info);
    LogCapture log;
    REQUIRE(table->loadDefaultProvider(LP64).has_value());
    setLogLevel(LogLevel::Warning);
    CHECK(table->slotInfo(LP64).library_path == aocl);
    const auto text = log.str();
    INFO(text);
    CHECK(has(text, "dense.lp64.provider = auto: skipping 'mkl' (refuse_runtime: refused: a second LLVM-family OpenMP runtime"));
    CHECK(has(text, "libomp-testb" + kSharedSuffix + "' cannot share the process with"));
    CHECK(has(text, "libomp-testa" + kSharedSuffix + "', which has started in this process"));
    CHECK(has(text, "'aocl' won"));
    CHECK_FALSE(warns(text)); // a refusal under auto is an Info
}

#ifndef __APPLE__ // macOS binds each name to the library it was linked with, so exports never collide
TEST_CASE("auto: a candidate already loaded elsewhere that collides with global scope is skipped", "[auto][loaded]") {
    // A wheel-style RTLD_GLOBAL load of the aocl stand-in, next to another
    // object defining the same names: adopted at prepare, its exports collide,
    // so `auto` skips it and `mkl` wins. A named `aocl` in the same state only
    // warns and is used.
    const auto root = freshRoot("loaded");
    const auto aocl = plantFixture(root, kAoclLp64);
    const auto mkl = plantFixture(root, kMkl);
    REQUIRE(dlopen(PLAIN_PROVIDER_LIB, RTLD_NOW | RTLD_GLOBAL) != nullptr);
    REQUIRE(dlopen(aocl.c_str(), RTLD_NOW | RTLD_GLOBAL) != nullptr);

    auto table = tableWith(
        {
            {"BLASIUS_DENSE_LP64_PROVIDER",   "auto"                     },
            {"BLASIUS_DENSE_LP64_AUTO_ORDER", "aocl,mkl"                 },
            {"MKLROOT",                       (root / "mklroot").string()},
    },
        root);
    setLogLevel(LogLevel::Info);
    std::string text;
    {
        LogCapture log;
        REQUIRE(table->loadDefaultProvider(LP64).has_value());
        text = log.str();
    }
    INFO(text);
    CHECK(table->slotInfo(LP64).library_path == mkl);
    CHECK(
        has(text, "dense.lp64.provider = auto: skipping 'aocl' (rebind: provider isolation failed: loaded before BLASius opened it, and "));
    CHECK(has(text, "exported name(s) also defined by '" + std::string{PLAIN_PROVIDER_LIB} + "'"));
    CHECK_FALSE(warns(text));

    // Named: one Warning, and used anyway.
    auto named = tableWith(
        {
            {"BLASIUS_DENSE_LP64_PROVIDER", "aocl"},
    },
        root);
    {
        LogCapture log;
        REQUIRE(named->loadDefaultProvider(LP64).has_value());
        text = log.str();
    }
    setLogLevel(LogLevel::Warning);
    const auto info = named->slotInfo(LP64);
    CHECK(info.library_path == aocl);
    CHECK(info.binding_mode == BindingMode::DynamicLink);
    CHECK(info.isolation.collisions > 0);
    CHECK(has(text, "blasius[warning]: provider '" + aocl + "' was loaded before BLASius opened it"));
}
#endif

TEST_CASE("set_provider(auto) after resolution Swaps to the best available provider", "[auto][swap]") {
    const auto root = freshRoot("swap");
    const auto mkl = plantFixture(root, kMkl);
    cfg::resolver resolver{
        optionsWith({{"BLASIUS_DENSE_LP64_AUTO_ORDER", "aocl,mkl"}, {"MKLROOT", (root / "mklroot").string()}}
        )
    };
    DispatchTable dense{resolver};
    dense.setDiscovery(fakeDiscovery(root));
    sparse::SparseSlots sparse{resolver};
    Configuration conf{resolver, dense, sparse};

    // First use: nothing named, so the Default search.
    REQUIRE(dense.loadDefaultProvider(LP64).has_value());
    REQUIRE(isBaselineName(dense.slotInfo(LP64).provider_name, LP64));
    REQUIRE(resolver.is_resolved(cfg::surface::dense, cfg::width::lp64));

    setLogLevel(LogLevel::Info);
    LogCapture log;
    const auto r = conf.provider(cfg::tier::application, cfg::slot::dense_lp64, word("auto"));
    setLogLevel(LogLevel::Warning);
    CHECK(r.code == status::ok);
    CHECK(r.swap_attempted);
    CHECK(r.swap == Status::Ok);
    const auto info = dense.slotInfo(LP64);
    CHECK(info.library_path == mkl);
    CHECK(info.swap_count == 2);
    CHECK(ddotOf(dense, LP64) == 320.0);
    CHECK(has(log.str(), "'mkl' won"));
    const auto p = resolver.report(cfg::field::provider, cfg::surface::dense, cfg::width::lp64);
    CHECK(p.value == "auto");
    CHECK(p.prov.src == cfg::source::application);

    // With nothing usable it Swaps to the Baseline provider.
    REQUIRE(resolver.auto_order(cfg::tier::application, cfg::slot::dense_lp64, {}).code == status::ok);
    const auto r2 = conf.provider(cfg::tier::application, cfg::slot::dense_lp64, word("auto"));
    CHECK(r2.swap == Status::Ok);
    CHECK(isBaselineName(dense.slotInfo(LP64).provider_name, LP64));
    CHECK(dense.slotInfo(LP64).swap_count == 3);
}

TEST_CASE("sparse.provider = auto leaves sparse on the reference provider", "[auto][sparse]") {
    cfg::resolver resolver{
        optionsWith({{"BLASIUS_SPARSE_LP64_PROVIDER", "auto"}, {"BLASIUS_DENSE_LP64_AUTO_ORDER", "mkl"}}
        )
    };
    DispatchTable dense{resolver};
    sparse::SparseSlots sparse{resolver};
    Configuration conf{resolver, dense, sparse};

    setLogLevel(LogLevel::Info);
    LogCapture log;
    CHECK(sparse.active(LP64)->name == sparse::kReferenceName);
    CHECK(has(log.str(), "sparse.lp64.provider = auto (env BLASIUS_SPARSE_LP64_PROVIDER): sparse takes no part in auto"));
    CHECK(resolver.view(cfg::surface::sparse, cfg::width::lp64).auto_order.empty());

    // A Swap to auto after resolution stays there too.
    const auto r = conf.provider(cfg::tier::application, cfg::slot::sparse_lp64, word("auto"));
    setLogLevel(LogLevel::Warning);
    CHECK(r.swap_attempted);
    CHECK(r.swap == Status::Ok);
    CHECK(sparse.active(LP64)->name == sparse::kReferenceName);
}

// ---- Opt-in real run ---------------------------------------------------------

namespace {

std::optional<presets::Provider> presetOf(std::string_view word) {
    for (const auto& info : presets::kProviders) {
        if (info.word == word) { return info.provider; }
    }
    return std::nullopt;
}

/** @brief Where the system library directories hold a loader name, or empty. */
fs::path onLoaderPath(const std::string& name) {
    const std::initializer_list<const char*> dirs{
        "/usr/lib",
        "/usr/lib64",
        "/usr/local/lib",
        "/usr/lib/x86_64-linux-gnu",
        "/usr/lib/aarch64-linux-gnu",
        "/lib/x86_64-linux-gnu",
        "/lib/aarch64-linux-gnu",
    };
    for (const char* dir : dirs) {
        if (fs::exists(fs::path{dir} / name)) { return fs::path{dir} / name; }
    }
    return {};
}

#ifdef __ELF__
/** @brief Reads `n` objects of `T` at byte offset `at` of `in`; empty on a short read. */
template <typename T>
std::vector<T> readAt(std::ifstream& in, std::uint64_t at, std::uint64_t n) {
    std::vector<T> out(n);
    in.seekg(static_cast<std::streamoff>(at));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): ELF headers and symbols are plain structs read as bytes
    if (!in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(n * sizeof(T)))) { out.clear(); }
    return out;
}

/**
 * @brief Whether the ELF64 file at `file` defines `name` in its dynamic symbol table.
 *
 * The soname does not reveal an OpenBLAS ILP64 build's names (presets/providers.toml:
 * Arch's `libopenblas64_.so` links to the plain-named `libopenblas_64.so.0`), so the test
 * reads them, as the resolver's `check_responds` step finds them, without loading the file.
 * A file it cannot read as ELF64 is not ruled out.
 */
bool definesName(const fs::path& file, std::string_view name) {
    std::ifstream in{file, std::ios::binary};
    const auto eh = readAt<Elf64_Ehdr>(in, 0, 1);
    if (eh.empty() ||
        std::string_view{reinterpret_cast<const char*>(eh[0].e_ident), SELFMAG} !=
            ELFMAG || // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): e_ident is bytes
        eh[0].e_ident[EI_CLASS] != ELFCLASS64) {
        return true;
    }
    const auto sections = readAt<Elf64_Shdr>(in, eh[0].e_shoff, eh[0].e_shnum);
    for (const auto& dynsym : sections) {
        if (dynsym.sh_type != SHT_DYNSYM || dynsym.sh_link >= sections.size()) { continue; }
        const auto& strtab = sections[dynsym.sh_link];
        const auto strings = readAt<char>(in, strtab.sh_offset, strtab.sh_size);
        const auto symbols = readAt<Elf64_Sym>(in, dynsym.sh_offset, dynsym.sh_size / sizeof(Elf64_Sym));
        return std::ranges::any_of(symbols, [&](const Elf64_Sym& sym) {
            return sym.st_shndx != SHN_UNDEF && sym.st_name < strings.size() && std::string_view{&strings[sym.st_name]} == name;
        });
    }
    return true;
}
#else
/** @brief Whether the file at `file` defines `name`: not read here, so never ruled out. */
bool definesName(const fs::path& /*file*/, std::string_view /*name*/) { return true; }
#endif

/** @brief The Fortran `ddot` under `m`, the name every BLAS provider of the presets exports. */
std::string fortranDdot(const presets::Mangling& m) {
    return std::string{m.f_prefix} + "ddot" + (m.f_underscore ? "_" : "") + std::string{m.f_suffix};
}

/** @brief Whether two artifacts export the same names (the resolver's `sameNames`). */
bool sameMangling(const presets::Mangling& a, const presets::Mangling& b) {
    return a.c_prefix == b.c_prefix && a.c_suffix == b.c_suffix && fortranDdot(a) == fortranDdot(b);
}

/** @brief A word's first usable candidate at a width: the paths it may land on, and the names they export. */
struct Present {
    std::vector<std::string> paths; /**< every candidate here that exports the first one's names */
    presets::Mangling mangling{};   /**< the names the first candidate exports */
};

/**
 * @brief What discovery finds for `word` at `width` here that `auto` can really land on.
 *
 * A candidate counts when its file is present (found in a location, or a loader name the
 * system directories hold) and exports its artifact's names. When `other` is the word's
 * candidate already prepared at the other width and the presets say both widths export the
 * same names, a candidate under those names is refused at prepare
 * (`refuse_conflicts`), so it does not count either: on Arch, LP64 on `openblas` leaves the
 * plain-named ILP64 `libopenblas_64.so.0` unusable.
 */
std::optional<Present> presentFor(std::string_view word, cfg::IndexWidth width, const std::optional<presets::Mangling>& other) {
    const auto preset = presetOf(word);
    const auto platform = cfg::hostPlatform();
    if (!preset || !platform) { return std::nullopt; }
    const auto* facts = presets::find_facts(*preset, *platform);
    const bool sameNamesRefused = other && facts != nullptr && facts->same_names_both_widths;
    std::optional<Present> out;
    for (const auto& d : providers::discover(*preset, *platform, width, blasius::threading::unset).found) {
        const fs::path file = d.kind == presets::LocationKind::Loader ? onLoaderPath(d.path) : fs::path{d.path};
        const auto& m = d.artifact->mangling;
        if (file.empty() || !definesName(file, fortranDdot(m))) { continue; }
        if (sameNamesRefused && sameMangling(m, *other)) { continue; }
        if (!out) { out = Present{.paths = {}, .mangling = m}; }
        if (sameMangling(m, out->mangling)) { out->paths.push_back(d.path); }
    }
    return out;
}

std::string slotPath(blasius_slot slot) {
    blasius_slot_info info{};
    char buf[4096];
    size_t needed = 0;
    REQUIRE(blasius_get_slot_info(slot, &info, buf, sizeof buf, &needed) == BLASIUS_STATUS_OK);
    REQUIRE(info.active != 0);
    return info.library_path != nullptr ? info.library_path : "";
}

} // namespace

TEST_CASE("Opt-in: auto lands on the first available word of this machine's row", "[auto][real]") {
    // `mkl` from the PyPI wheel, as the one-word real test finds it.
    if (std::getenv("MKLROOT") == nullptr) {
        const char* over = std::getenv("BLASIUS_TEST_MKLROOT");
        const fs::path mklroot = over != nullptr && *over != '\0' ? over : BLASIUS_TEST_MKLROOT;
        if (fs::exists(mklroot / "lib" / "libmkl_rt.so.3")) { ::setenv("MKLROOT", mklroot.c_str(), 1); }
    }
    ::setenv("BLASIUS_DENSE_ALL_PROVIDER", "auto", 1);
    ::setenv("BLASIUS_LOG", "info", 1);

    // This machine's row (cpu vendor, or the build's order).
    const auto order = cfg::process_resolver().view(cfg::surface::dense, cfg::width::lp64).auto_order;
    std::string row;
    for (const auto& w : order) {
        row += (row.empty() ? "" : ",") + w;
    }
    const char* expect = std::getenv("BLASIUS_EXPECT_PROVIDER");
    // LP64 resolves first (blasius_load_all), so ILP64 sees what LP64 prepared.
    std::map<cfg::IndexWidth, std::pair<std::string, std::vector<std::string>>> want;
    std::optional<std::pair<std::string, presets::Mangling>> lp64Winner;
    for (const auto width : {LP64, ILP64}) {
        for (const auto& w : order) {
            const auto other = width == ILP64 && lp64Winner && lp64Winner->first == w ? std::optional{lp64Winner->second} : std::nullopt;
            if (auto present = presentFor(w, width, other)) {
                if (width == LP64) { lp64Winner = {w, present->mangling}; }
                want[width] = {w, std::move(present->paths)};
                break;
            }
        }
    }
    // An empty row (macOS on Intel) has nothing to find: `auto` is the Baseline provider there.
    if (want.empty() && !order.empty()) {
        if (expect != nullptr && std::string{expect} == "auto") {
            FAIL("BLASIUS_EXPECT_PROVIDER=auto but no word of '" << row << "' is here");
        }
        SKIP("no word of this machine's row '" << row << "' has a library here");
    }

    std::string log;
    {
        LogCapture capture;
        blasius_slot_status st[2];
        size_t n = 0;
        REQUIRE(blasius_load_all(st, 2, &n) == BLASIUS_STATUS_OK);
        log = capture.str();
    }
    INFO(log);
    for (const auto& [width, w] : want) {
        const auto& [word_found, paths] = w;
        const auto path = slotPath(width == ILP64 ? BLASIUS_DENSE_ILP64 : BLASIUS_DENSE_LP64);
        INFO((width == ILP64 ? "ILP64" : "LP64") << " on '" << path << "', want '" << word_found << "'");
        CHECK(std::ranges::find(paths, path) != paths.end());
        CHECK(has(log, std::string{"dense."} + (width == ILP64 ? "ilp64" : "lp64") + ".provider = auto: '" + word_found + "' won"));
    }
    // A width no word can serve here ends at the Baseline provider.
    for (const auto width : {LP64, ILP64}) {
        if (want.contains(width)) { continue; }
        const auto why = order.empty() ? std::string{"auto_order is empty"} : "no word of '" + row + "' could be used";
        CHECK(has(log, std::string{"dense."} + (width == ILP64 ? "ilp64" : "lp64") + ".provider = auto: " + why));
    }
}
// NOLINTEND(concurrency-mt-unsafe)
// NOLINTEND(bugprone-unchecked-optional-access)
