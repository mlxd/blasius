// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_one_word.cpp
 * @brief One-word providers end to end (ADR 0007): what a
 *        Slot does with the library discovery finds, or does not find.
 *
 * - Every word that is unavailable (nothing found, its library fails
 *   to load, or not offered on this platform) logs a Warning and lands
 *   on the Baseline provider; a programmatic Swap to it fails and
 *   keeps the old provider; under on_missing=abort the first call
 *   aborts (death tests).
 * - A word discovery finds is loaded from the discovered path, logged
 *   at Info with the location kind, and shown in introspection. A
 *   plain-names fixture stands in for libmkl_rt and libflame in a fake
 *   filesystem, so this runs without either installed.
 * - Opt-in real providers ([real]): `mkl` through MKLROOT (the PyPI
 *   wheel in examples/.venv) and `openblas` by loader name. Each skips
 *   when its library is absent, and fails instead under
 *   BLASIUS_EXPECT_PROVIDER=<word>.
 *
 * The Shipped baseline is staged next to this executable, as in
 * test_shipped_baseline.cpp (or embedded and registered). Cases that go
 * through the exported C ABI use the process-wide table, so ctest runs
 * every case in its own process.
 */
// NOLINTBEGIN(concurrency-mt-unsafe): the test sets and reads the process environment on the Catch2 thread, before the code under test reads it
#include <catch2/catch_test_macros.hpp>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "blasius/blasius.h"
#include "blasius/blasius_runtime.h"
#include "blasius_test_nocore.h"
#include "dispatch_table.hpp"
#include "logging.hpp"
#include "registry.hpp"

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

const char* widthText(cfg::IndexWidth w) { return w == ILP64 ? "ILP64" : "LP64"; }

bool isBaselineName(const std::string& provider_name, cfg::IndexWidth width) {
    if (kEmbedded) { return provider_name == "shipped-baseline"; }
    return provider_name.starts_with(width == ILP64 ? "libblasius_openblas_ilp64" : "libblasius_openblas_lp64");
}

/** @brief The provider words with presets, besides the Shipped baseline. */
const std::vector<std::string> kWords = {"openblas", "scipy-openblas", "netlib", "mkl", "aocl", "armpl", "accelerate"};

/** @brief The platform a fake filesystem with mkl or aocl in it stands for, whatever the tests run on. */
constexpr auto kLinux = presets::Platform::LinuxX8664;

/** @brief An empty fake filesystem root for one case. */
fs::path freshRoot(const std::string& name) {
    const auto root = fs::path{BLASIUS_TEST_TMP_DIR} / "one_word" / name;
    fs::remove_all(root);
    fs::create_directories(root);
    return root;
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
 * @brief A private table whose resolver sees only `env`, discovering in `root` (no loader search: a
 *        fake filesystem's loader finds nothing), laid out as `platform`'s.
 */
std::unique_ptr<DispatchTable> tableWith(const std::map<std::string, std::string>& env, const fs::path& root,
                                         std::optional<presets::Platform> platform = cfg::hostPlatform()) {
    cfg::resolver_options opts;
    opts.getenv_fn = fakeEnv(env);
    opts.read_file = [](const std::string&, std::string&) { return false; };
    opts.library_dir = [] { return std::string{}; };
    auto table = std::make_unique<DispatchTable>(std::move(opts));
    providers::DiscoveryContext ctx;
    ctx.platform = platform;
    ctx.root = root;
    ctx.loader = false;
    ctx.binding = [](std::string_view, cfg::IndexWidth) { return std::optional<std::string>{}; };
    table->setDiscovery(std::move(ctx)); // env left empty: the resolver's fake env
    return table;
}

// NOLINTNEXTLINE(modernize-use-string-view): callers build std::strings from it
std::string providerKey(cfg::IndexWidth w) { return w == ILP64 ? "BLASIUS_DENSE_ILP64_PROVIDER" : "BLASIUS_DENSE_LP64_PROVIDER"; }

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

struct DeathResult {
    bool aborted{false};
    std::string output; /**< the child's stderr */
};

/**
 * @brief Runs `body` in a forked child that is expected to abort, with its stderr piped back and
 *        core dumps off.
 */
DeathResult runAborting(const std::function<void()>& body) {
    int fds[2];
    REQUIRE(pipe(fds) == 0);
    std::fflush(nullptr);
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        blasius_test_no_core_dumps();
        std::signal(SIGABRT, SIG_DFL);
        close(fds[0]);
        dup2(fds[1], 2);
        body();
        _exit(0);
    }
    close(fds[1]);
    DeathResult result;
    char buf[512];
    while (auto n = read(fds[0], buf, sizeof buf)) {
        if (n < 0) { break; }
        result.output.append(buf, static_cast<std::size_t>(n));
    }
    close(fds[0]);
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    result.aborted = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
    return result;
}

/** @brief Puts the plain-names fixture at `root/rel`, standing in for a vendor library. */
void plantFixture(const fs::path& root, const std::string& rel) {
    const auto to = root / rel;
    fs::create_directories(to.parent_path());
    fs::copy_file(PLAIN_PROVIDER_LIB, to, fs::copy_options::overwrite_existing);
}

const double kX[3] = {1, 2, 3};
const double kY[3] = {4, 5, 6}; // x . y = 32

} // namespace

TEST_CASE("Every unavailable word Warns and lands on the Baseline provider", "[one_word][unavailable]") {
    setLogLevel(LogLevel::Warning);
    for (const auto& word : kWords) {
        for (const auto width : {LP64, ILP64}) {
            INFO(word << " " << widthText(width));
            const auto root = freshRoot("unavailable-" + word);
            auto table = tableWith(
                {
                    {providerKey(width), word},
            },
                root);
            LogCapture log;
            REQUIRE(table->loadDefaultProvider(width).has_value());
            const auto info = table->slotInfo(width);
            CHECK(isBaselineName(info.provider_name, width));
            const auto text = log.str();
            CHECK(text.find("blasius[warning]") != std::string::npos);
            CHECK(text.find("= '" + word + "'") != std::string::npos);
            CHECK(text.find("falling back to the Default search") != std::string::npos);
            // Where it looked, or that this platform does not offer it.
            CHECK(
                (text.find("not found: searched") != std::string::npos || text.find("not offered on this platform") != std::string::npos));
        }
    }
}

TEST_CASE("A word whose library is found but fails to load Warns and lands on the Baseline provider", "[one_word][unavailable]") {
    setLogLevel(LogLevel::Warning);
    const auto root = freshRoot("broken-mkl");
    fs::create_directories(root / "mklroot/lib");
    std::ofstream{root / "mklroot/lib/libmkl_rt.so.3"} << "not a shared object\n";
    auto table = tableWith(
        {
            {"BLASIUS_DENSE_LP64_PROVIDER", "mkl"                      },
            {"MKLROOT",                     (root / "mklroot").string()},
    },
        root, kLinux);
    LogCapture log;
    REQUIRE(table->loadDefaultProvider(LP64).has_value());
    CHECK(isBaselineName(table->slotInfo(LP64).provider_name, LP64));
    CHECK(log.str().find("dense.lp64.provider = 'mkl'") != std::string::npos);
    CHECK(log.str().find("falling back to the Default search") != std::string::npos);
}

TEST_CASE("A programmatic Swap to an unavailable word fails and keeps the old provider", "[one_word][unavailable][swap]") {
    setLogLevel(LogLevel::Error);
    for (const auto& word : kWords) {
        for (const auto width : {LP64, ILP64}) {
            INFO(word << " " << widthText(width));
            auto table = tableWith({}, freshRoot("swap-" + word));
            REQUIRE(table->loadDefaultProvider(width).has_value());
            const auto before = table->slotInfo(width);
            REQUIRE(isBaselineName(before.provider_name, width));

            const auto w = width == ILP64 ? cfg::width::ilp64 : cfg::width::lp64;
            provider_spec spec;
            spec.name = word;
            const auto choice = table->resolver().preview(cfg::field::provider, cfg::make_slot(cfg::surface::dense, w), w, spec);
            REQUIRE(choice.has_value());
            CHECK_FALSE(table->swapTo(width, *choice).has_value());
            const auto after = table->slotInfo(width);
            CHECK(after.library_path == before.library_path);
            CHECK(after.swap_count == before.swap_count);
        }
    }
}

TEST_CASE("Under on_missing=abort an unavailable word aborts the first call", "[one_word][unavailable][death]") {
    const auto root = freshRoot("abort");
    for (const auto& word : kWords) {
        INFO(word);
        const auto result = runAborting([&] {
            ::setenv("BLASIUS_DENSE_LP64_PROVIDER", word.c_str(), 1);
            ::setenv("BLASIUS_ON_MISSING", "abort", 1);
            providers::DiscoveryContext ctx;
            ctx.root = root;
            ctx.loader = false;
            ctx.binding = [](std::string_view, cfg::IndexWidth) { return std::optional<std::string>{}; };
            DispatchTable::instance().setDiscovery(std::move(ctx));
            (void)blasius_cblas_ddot(3, kX, 1, kY, 1);
        });
        CHECK(result.aborted);
        CHECK(result.output.find("dense.lp64.provider = '" + word + "'") != std::string::npos);
        CHECK(result.output.find("on_missing=abort") != std::string::npos);
    }
}

TEST_CASE("A found word is loaded from the discovered path, logged at Info and shown in introspection", "[one_word][found]") {
    setLogLevel(LogLevel::Info);
    const auto root = freshRoot("found-mkl");
    plantFixture(root, "mklroot/lib/libmkl_rt.so.3");
    plantFixture(root, "opt/intel/oneapi/mkl/latest/lib/libmkl_rt.so.3");
    auto table = tableWith(
        {
            {"BLASIUS_DENSE_ALL_PROVIDER", "mkl"                      },
            {"MKLROOT",                    (root / "mklroot").string()},
    },
        root, kLinux);
    LogCapture log;
    REQUIRE(table->loadDefaultProvider(LP64).has_value());
    REQUIRE(table->loadDefaultProvider(ILP64).has_value());
    setLogLevel(LogLevel::Warning);

    const auto want = (root / "mklroot/lib/libmkl_rt.so.3").string();
    for (const auto width : {LP64, ILP64}) {
        INFO(widthText(width));
        const auto info = table->slotInfo(width);
        CHECK(info.library_path == want);
        CHECK(info.provider_name == "libmkl_rt.so.3");
        CHECK(info.suffix == (width == ILP64 ? "_64" : ""));
        using Ddot = double (*)(long long, const double*, long long, const double*, long long);
        using Ddot32 = double (*)(int, const double*, int, const double*, int);
        const auto l = table->lookup("cblas_ddot", width);
        REQUIRE(l.fn != nullptr);
        const double r = width == ILP64 ? reinterpret_cast<Ddot>(l.fn)(3, kX, 1, kY, 1) : reinterpret_cast<Ddot32>(l.fn)(3, kX, 1, kY, 1);
        CHECK(r == 320.0); // the fixture's 10 x (x . y)
    }
    CHECK(log.str().find("blasius[info]: swapped lp64 from no provider to '" + want +
                         "' (mkl, found through vendor env var $MKLROOT/lib)") != std::string::npos);
}

TEST_CASE("A oneMKL handed in by the Python package serves only when mkl is named", "[one_word][found]") {
    const auto root = freshRoot("pip-mkl");
    plantFixture(root, "venv/lib/libmkl_rt.so.3");
    const auto lib = (root / "venv/lib/libmkl_rt.so.3").string();
    for (const bool named : {false, true}) {
        INFO("named: " << named);
        std::map<std::string, std::string> env;
        if (named) { env.emplace("BLASIUS_DENSE_ALL_PROVIDER", "mkl"); }
        auto table = tableWith(env, root, kLinux);
        providers::DiscoveryContext ctx;
        ctx.platform = kLinux;
        ctx.root = root;
        ctx.loader = false;
        ctx.binding = [&](std::string_view word, cfg::IndexWidth) {
            return word == "mkl" ? std::optional{(root / "venv/lib").string()} : std::nullopt;
        };
        table->setDiscovery(std::move(ctx));
        for (const auto width : {LP64, ILP64}) {
            INFO(widthText(width));
            REQUIRE(table->loadDefaultProvider(width).has_value());
            const auto info = table->slotInfo(width);
            if (named) {
                CHECK(info.library_path == lib);
            } else {
                CHECK(isBaselineName(info.provider_name, width));
            }
        }
    }
}

TEST_CASE("aocl loads the MT tree by default and the ST tree under threading=serial", "[one_word][found][threading]") {
    setLogLevel(LogLevel::Info);
    const auto root = freshRoot("found-aocl");
    const std::string mt = "opt/AMD/aocl/aocl-linux-gcc-5.3.0/gcc/MT/lib_LP64/libflame.so";
    const std::string st = "opt/AMD/aocl/aocl-linux-gcc-5.3.0/gcc/ST/lib_LP64/libflame.so";
    plantFixture(root, mt);
    plantFixture(root, st);
    plantFixture(root, "opt/AMD/aocl/aocl-linux-gcc-5.1.0/gcc/MT/lib_LP64/libflame.so");

    auto threaded = tableWith(
        {
            {"BLASIUS_DENSE_LP64_PROVIDER", "aocl"},
    },
        root, kLinux);
    auto serial = tableWith(
        {
            {"BLASIUS_DENSE_LP64_PROVIDER", "aocl,threading=serial"},
    },
        root, kLinux);
    LogCapture log;
    REQUIRE(threaded->loadDefaultProvider(LP64).has_value());
    REQUIRE(serial->loadDefaultProvider(LP64).has_value());
    setLogLevel(LogLevel::Warning);
    CHECK(threaded->slotInfo(LP64).library_path == (root / mt).string());
    CHECK(serial->slotInfo(LP64).library_path == (root / st).string());
    CHECK(log.str().find("(aocl, found through install directory /opt/AMD/aocl/aocl-linux-gcc-*/gcc/MT)") != std::string::npos);
    CHECK(log.str().find("(aocl, found through install directory /opt/AMD/aocl/aocl-linux-gcc-*/gcc/ST)") != std::string::npos);
}

TEST_CASE("The vendor variables come through the table's environment reader", "[one_word][found][secure]") {
    // The resolver's reader (secure_env by default) is the one discovery uses:
    // a reader that returns nothing for MKLROOT, as in a setuid process, makes
    // the fixture under $MKLROOT invisible, even though the process has it set.
    setLogLevel(LogLevel::Error);
    const auto root = freshRoot("reader");
    plantFixture(root, "mklroot/lib/libmkl_rt.so.3");
    ::setenv("MKLROOT", (root / "mklroot").c_str(), 1);
    auto table = tableWith(
        {
            {"BLASIUS_DENSE_LP64_PROVIDER", "mkl"},
    },
        root);
    REQUIRE(table->loadDefaultProvider(LP64).has_value());
    ::unsetenv("MKLROOT");
    CHECK(isBaselineName(table->slotInfo(LP64).provider_name, LP64));
}

// ---- Opt-in real providers ---------------------------------------------------

namespace {

bool expectedProvider(const char* word) {
    const char* e = std::getenv("BLASIUS_EXPECT_PROVIDER");
    return e != nullptr && std::string{e} == word;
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

#ifndef __APPLE__ // oneMKL is supported on Linux only
TEST_CASE("Opt-in: mkl is found through MKLROOT (the PyPI mkl wheel)", "[one_word][real][mkl]") {
    const char* over = std::getenv("BLASIUS_TEST_MKLROOT");
    const fs::path mklroot = over != nullptr && *over != '\0' ? over : BLASIUS_TEST_MKLROOT;
    bool present = false;
    std::error_code ec;
    for (fs::directory_iterator it{mklroot / "lib", ec}, end; !ec && it != end; it.increment(ec)) {
        present = present || it->path().filename().string().starts_with("libmkl_rt.so");
    }
    if (!present) {
        if (expectedProvider("mkl")) { FAIL("BLASIUS_EXPECT_PROVIDER=mkl but no libmkl_rt.so* in " << (mklroot / "lib")); }
        SKIP("no libmkl_rt.so* in " << (mklroot / "lib") << "; set BLASIUS_TEST_MKLROOT to run");
    }
    ::setenv("MKLROOT", mklroot.c_str(), 1);
    ::setenv("BLASIUS_DENSE_ALL_PROVIDER", "mkl", 1);
    ::setenv("BLASIUS_LOG", "info", 1);

    blasius_slot_status st[4];
    size_t n = 0;
    std::string log;
    {
        LogCapture capture;
        REQUIRE(blasius_load_all(st, 4, &n) == BLASIUS_STATUS_OK);
        log = capture.str();
    }
    for (size_t i = 0; i < n; ++i) {
        CHECK(st[i].status == BLASIUS_STATUS_OK);
    }
    for (const auto slot : {BLASIUS_DENSE_LP64, BLASIUS_DENSE_ILP64}) {
        const auto path = slotPath(slot);
        INFO(path);
        CHECK(path.rfind((mklroot / "lib" / "libmkl_rt.so").string(), 0) == 0);
    }
    CHECK(log.find("(mkl, found through vendor env var $MKLROOT/lib)") != std::string::npos);
    void (*fn)() = nullptr;
    REQUIRE(blasius_lookup("cblas_ddot", BLASIUS_WIDTH_ILP64, &fn) == BLASIUS_STATUS_OK);
    using Ddot = double (*)(long long, const double*, long long, const double*, long long);
    CHECK(reinterpret_cast<Ddot>(fn)(3, kX, 1, kY, 1) == 32.0);
}

#endif

#ifdef __APPLE__
TEST_CASE("Opt-in: openblas is found in the Homebrew keg", "[one_word][real][openblas]") {
    std::string file;
    for (const char* prefix : {"/opt/homebrew", "/usr/local"}) {
        const auto p = fs::path{prefix} / "opt/openblas/lib/libopenblas.dylib";
        if (file.empty() && fs::exists(p)) { file = p.string(); }
    }
    if (file.empty()) {
        if (expectedProvider("openblas")) { FAIL("BLASIUS_EXPECT_PROVIDER=openblas but Homebrew has no openblas keg"); }
        SKIP("Homebrew has no openblas keg");
    }
    ::setenv("BLASIUS_DENSE_LP64_PROVIDER", "openblas", 1);
    ::setenv("BLASIUS_LOG", "info", 1);
    blasius_slot_status st[2];
    size_t n = 0;
    std::string log;
    {
        LogCapture capture;
        REQUIRE(blasius_load_all(st, 2, &n) == BLASIUS_STATUS_OK);
        log = capture.str();
    }
    REQUIRE(n == 1);
    CHECK(st[0].status == BLASIUS_STATUS_OK);
    CHECK(slotPath(BLASIUS_DENSE_LP64) == file);
    INFO(log);
    CHECK(log.find("(openblas, found through Homebrew keg") != std::string::npos);
    void (*fn)() = nullptr;
    REQUIRE(blasius_lookup("cblas_ddot", BLASIUS_WIDTH_LP64, &fn) == BLASIUS_STATUS_OK);
    using Ddot32 = double (*)(int, const double*, int, const double*, int);
    CHECK(reinterpret_cast<Ddot32>(fn)(3, kX, 1, kY, 1) == 32.0);
}
#else
TEST_CASE("Opt-in: openblas is found by loader name", "[one_word][real][openblas]") {
    // Where the distro puts the run-time soname; the loader's search is what
    // finds it, these only say whether there is anything to find.
    std::string file;
    for (const char* dir : {
             "/usr/lib",
             "/usr/lib64",
             "/usr/lib/x86_64-linux-gnu",
             "/usr/lib/aarch64-linux-gnu",
             "/lib/x86_64-linux-gnu",
             "/lib/aarch64-linux-gnu",
         }) {
        const auto p = fs::path{dir} / "libopenblas.so.0";
        if (fs::exists(p)) {
            file = p.string();
            break;
        }
    }
    if (file.empty()) {
        if (expectedProvider("openblas")) {
            FAIL("BLASIUS_EXPECT_PROVIDER=openblas but no libopenblas.so.0 in the system library directories");
        }
        SKIP("no libopenblas.so.0 in the system library directories");
    }
    ::setenv("BLASIUS_DENSE_LP64_PROVIDER", "openblas", 1);
    ::setenv("BLASIUS_LOG", "info", 1);
    blasius_slot_status st[2];
    size_t n = 0;
    std::string log;
    {
        LogCapture capture;
        REQUIRE(blasius_load_all(st, 2, &n) == BLASIUS_STATUS_OK);
        log = capture.str();
    }
    REQUIRE(n == 1);
    CHECK(st[0].status == BLASIUS_STATUS_OK);
    CHECK(slotPath(BLASIUS_DENSE_LP64) == "libopenblas.so.0");
    // The loader's search opened the distro's file.
    CHECK(dlopen(file.c_str(), RTLD_LAZY | RTLD_NOLOAD) != nullptr);
    // It may name another link to that file (/lib, or Debian's alternatives).
    const std::string before = "(openblas, found through loader name libopenblas.so.0, loaded from ";
    INFO(log);
    const auto at = log.find(before);
    REQUIRE(at != std::string::npos);
    const auto path = log.substr(at + before.size(), log.find(')', at) - at - before.size());
    CHECK(fs::equivalent(path, file));
    void (*fn)() = nullptr;
    REQUIRE(blasius_lookup("cblas_ddot", BLASIUS_WIDTH_LP64, &fn) == BLASIUS_STATUS_OK);
    using Ddot32 = double (*)(int, const double*, int, const double*, int);
    CHECK(reinterpret_cast<Ddot32>(fn)(3, kX, 1, kY, 1) == 32.0);
}
#endif
// NOLINTEND(concurrency-mt-unsafe)
