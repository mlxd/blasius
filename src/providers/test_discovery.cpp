// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_discovery.cpp
 * @brief One-word provider discovery (ADR 0007) over a fake
 *        filesystem root and a fake environment.
 *
 * Each word gets a table of cases: which files exist under the fake
 * root, which vendor variables are set, and what discovery must pick,
 * from which kind of location. Together they check the order (explicit
 * path, then the env var, then the dir the Python package hands in, then
 * the install directories, then the bare loader name), that a glob takes the highest version, and that the
 * threaded file is the default with `threading=serial` picking the
 * serial one.
 *
 * This executable defines its own secure_getenv, which libblasius
 * links against instead of libc's, to stand in for a setuid or setgid
 * process (where libc's returns null for everything). On macOS, which has no
 * secure_getenv, it defines the issetugid() that libblasius asks instead.
 */
// NOLINTBEGIN(bugprone-unchecked-optional-access): test assertions dereference the optional under test; the check does not model Catch2's REQUIRE
// NOLINTBEGIN(concurrency-mt-unsafe): the test sets and reads the process environment on the Catch2 thread, before the code under test reads it
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "blasius_private.h"
#include "discovery.hpp"
#include "registry.hpp"
#include "resolver.hpp"

namespace {
std::mutex g_mu;
bool g_secure = false; // pretend AT_SECURE is set
} // namespace

#ifdef __APPLE__
extern "C" int issetugid() {
    const std::scoped_lock lk(g_mu);
    return g_secure ? 1 : 0;
}
#else
extern "C" char* secure_getenv(const char* name) noexcept {
    {
        const std::scoped_lock lk(g_mu);
        if (g_secure) { return nullptr; }
    }
    return std::getenv(name);
}
#endif

using namespace blasius;
using namespace blasius::providers;
namespace cfg = blasius::config;
namespace fs = std::filesystem;
using presets::LocationKind;
using presets::Platform;

namespace {

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;

/** @brief A fresh, empty fake filesystem root for one case. */
fs::path freshRoot(const std::string& name) {
    const auto root = fs::path{BLASIUS_TEST_TMP_DIR} / "discovery" / name;
    fs::remove_all(root);
    fs::create_directories(root);
    return root;
}

/** @brief Create an empty file at @p p, and its directories. */
void touch(const fs::path& p) {
    fs::create_directories(p.parent_path());
    std::ofstream{p} << "fake\n";
}

/** @brief One discovery case: files under the root, the environment, and what must win. */
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding): fields in reading order; a handful of test cases
struct Case {
    std::string name;
    std::string word;
    Platform platform = Platform::LinuxX8664;
    cfg::IndexWidth width = LP64;
    blasius::threading threading = blasius::threading::unset;
    std::vector<std::string> files;         /**< relative to the root */
    std::map<std::string, std::string> env; /**< values may start with "@", meaning "<root>/" */
    std::string expect;                     /**< path relative to the root, or "=" + a verbatim name; empty: nothing found */
    LocationKind kind = LocationKind::Loader;
};

/** @brief The preset provider for @p word; fails the case for an unknown word. */
presets::Provider providerOf(const std::string& word) {
    for (const auto& info : presets::kProviders) {
        if (info.word == word) { return info.provider; }
    }
    FAIL("no provider word " << word);
    return presets::Provider::ShippedBaseline;
}

/** @brief A discovery context rooted at the fake filesystem @p root, reading @p env instead of the process environment. */
DiscoveryContext contextFor(const fs::path& root, const std::map<std::string, std::string>& env) {
    DiscoveryContext ctx;
    ctx.root = root;
    auto values = std::make_shared<std::map<std::string, std::string>>();
    for (const auto& [k, v] : env) {
        (*values)[k] = v.starts_with('@') ? (root / v.substr(1)).string() : v;
    }
    ctx.env = [values](const char* n) -> const char* {
        const auto it = values->find(n);
        return it == values->end() ? nullptr : it->second.c_str();
    };
    ctx.binding = [](std::string_view, cfg::IndexWidth) { return std::optional<std::string>{}; };
    return ctx;
}

/** @brief Set up case @p c and check the location discovery picks. */
void runCase(const Case& c) {
    INFO(c.word << ": " << c.name);
    const auto root = freshRoot(c.word + "-" + c.name);
    for (const auto& f : c.files) {
        touch(root / f);
    }
    const auto result = discover(providerOf(c.word), c.platform, c.width, c.threading, contextFor(root, c.env));
    if (c.expect.empty()) {
        CHECK(result.found.empty());
        return;
    }
    REQUIRE_FALSE(result.found.empty());
    const auto want = c.expect.starts_with('=') ? c.expect.substr(1) : (root / c.expect).string();
    CHECK(result.found.front().path == want);
    CHECK(result.found.front().kind == c.kind);
}

} // namespace

TEST_CASE("mkl: explicit path, then $MKLROOT, then the oneAPI directory, then the loader name", "[discovery][mkl]") {
    const std::vector<std::string> all = {"mklroot/lib/libmkl_rt.so.3", "opt/intel/oneapi/mkl/latest/lib/libmkl_rt.so.3"};
    const Case cases[] = {
        {
         .name = "env",
         .word = "mkl",
         .files = all,
         .env = {{"MKLROOT", "@mklroot"}},
         .expect = "mklroot/lib/libmkl_rt.so.3",
         .kind = LocationKind::Env,
         },
        {
         .name = "env-glob-highest",
         .word = "mkl",
         .files = {"mklroot/lib/libmkl_rt.so.2", "mklroot/lib/libmkl_rt.so.3", "mklroot/lib/libmkl_rt.so"},
         .env = {{"MKLROOT", "@mklroot"}},
         .expect = "mklroot/lib/libmkl_rt.so.3",
         .kind = LocationKind::Env,
         },
        {
         .name = "env-empty-dir", // $MKLROOT set but holding no libmkl_rt: the next location
            .word = "mkl",
         .files = {"mklroot/lib/libother.so", "opt/intel/oneapi/mkl/latest/lib/libmkl_rt.so.3"},
         .env = {{"MKLROOT", "@mklroot"}},
         .expect = "opt/intel/oneapi/mkl/latest/lib/libmkl_rt.so.3",
         .kind = LocationKind::Dir,
         },
        {
         .name = "install-dir",
         .word = "mkl",
         .files = all,
         .expect = "opt/intel/oneapi/mkl/latest/lib/libmkl_rt.so.3",
         .kind = LocationKind::Dir,
         },
        {
         .name = "relative-env", // a relative MKLROOT would search the current directory: ignored
            .word = "mkl",
         .files = {"opt/intel/oneapi/mkl/latest/lib/libmkl_rt.so.3"},
         .env = {{"MKLROOT", "mklroot"}},
         .expect = "opt/intel/oneapi/mkl/latest/lib/libmkl_rt.so.3",
         .kind = LocationKind::Dir,
         },
        {.name = "loader", .word = "mkl", .expect = "=libmkl_rt.so.3", .kind = LocationKind::Loader},
        {
         .name = "ilp64-same-file",
         .word = "mkl",
         .width = ILP64,
         .files = all,
         .env = {{"MKLROOT", "@mklroot"}},
         .expect = "mklroot/lib/libmkl_rt.so.3",
         .kind = LocationKind::Env,
         },
        {.name = "not-on-aarch64", .word = "mkl", .platform = Platform::LinuxAarch64, .files = all, .env = {{"MKLROOT", "@mklroot"}}},
    };
    for (const auto& c : cases) {
        runCase(c);
    }
}

TEST_CASE("mkl: an explicit path wins over everything discovery would find", "[discovery][mkl]") {
    const auto root = freshRoot("mkl-explicit");
    touch(root / "mklroot/lib/libmkl_rt.so.3");
    touch(root / "opt/intel/oneapi/mkl/latest/lib/libmkl_rt.so.3");
    touch(root / "mine/libmkl_rt.so.3");
    const auto ctx = contextFor(root,
                                {
                                    {"MKLROOT", "@mklroot"},
    });

    cfg::provider_choice word;
    word.from_default_search = false;
    word.stated.name = "mkl";
    word.effective = word.stated;
    word.preset = presets::Provider::Mkl;
    const auto discovered = candidatesFor(word, LP64, Platform::LinuxX8664, ctx);
    REQUIRE_FALSE(discovered.empty());
    CHECK(discovered.front().lib_path == (root / "mklroot/lib/libmkl_rt.so.3").string());
    CHECK(discovered.front().discovered == "vendor env var $MKLROOT/lib");
    CHECK(discovered.front().provider == "mkl");

    // path= names no word: that one library, as given.
    cfg::provider_choice path;
    path.from_default_search = false;
    path.stated.path = (root / "mine/libmkl_rt.so.3").string();
    path.stated.suffix = "_64";
    path.effective = path.stated;
    const auto explicit_ = candidatesFor(path, ILP64, Platform::LinuxX8664, ctx);
    REQUIRE(explicit_.size() == 1);
    CHECK(explicit_.front().lib_path == *path.stated.path);
    CHECK(explicit_.front().suffix == "_64");
    CHECK(explicit_.front().discovered.empty());

    // lib= likewise: the leaf name, for the loader's search.
    cfg::provider_choice lib;
    lib.from_default_search = false;
    lib.stated.lib = "libmkl_rt.so.2";
    lib.effective = lib.stated;
    const auto leaf = candidatesFor(lib, LP64, Platform::LinuxX8664, ctx);
    REQUIRE(leaf.size() == 1);
    CHECK(leaf.front().lib_path == "libmkl_rt.so.2");
}

TEST_CASE("mkl: the lib dir the Python package hands in comes after $MKLROOT and before the oneAPI directory", "[discovery][mkl]") {
    const auto root = freshRoot("mkl-pip");
    const auto pip = root / "venv/lib/libmkl_rt.so.3";
    touch(pip);
    touch(root / "mklroot/lib/libmkl_rt.so.3");
    touch(root / "opt/intel/oneapi/mkl/latest/lib/libmkl_rt.so.3");

    for (const auto width : {BLASIUS_WIDTH_LP64, BLASIUS_WIDTH_ILP64}) {
        REQUIRE(blasius_private_set_discovery_dir("mkl", width, pip.parent_path().c_str()) == BLASIUS_STATUS_OK);
    }
    for (const auto width : {LP64, ILP64}) {
        auto ctx = contextFor(root, {});
        ctx.binding = nullptr; // the process's directories
        const auto handed_in = discover(presets::Provider::Mkl, Platform::LinuxX8664, width, {}, ctx);
        REQUIRE(handed_in.found.size() == 1);
        CHECK(handed_in.found.front().path == pip.string());
        CHECK(handed_in.found.front().kind == LocationKind::Binding);
        CHECK(describe(handed_in.found.front()) == "lib dir from the Python package " + pip.parent_path().string());

        ctx = contextFor(root,
                         {
                             {"MKLROOT", "@mklroot"},
        });
        ctx.binding = nullptr;
        const auto env = discover(presets::Provider::Mkl, Platform::LinuxX8664, width, {}, ctx);
        REQUIRE(env.found.size() == 1);
        CHECK(env.found.front().path == (root / "mklroot/lib/libmkl_rt.so.3").string());
        CHECK(env.found.front().kind == LocationKind::Env);
    }

    // Uninstalled since the import: the next location, and a Warning says that it looked there.
    fs::remove(pip);
    auto ctx = contextFor(root, {});
    ctx.binding = nullptr;
    const auto gone = discover(presets::Provider::Mkl, Platform::LinuxX8664, LP64, {}, ctx);
    REQUIRE(gone.found.size() == 1);
    CHECK(gone.found.front().kind == LocationKind::Dir);
    CHECK(gone.searched == std::vector<std::string>{"$MKLROOT/lib (unset)", pip.parent_path().string()});

    for (const auto width : {BLASIUS_WIDTH_LP64, BLASIUS_WIDTH_ILP64}) {
        REQUIRE(blasius_private_set_discovery_dir("mkl", width, nullptr) == BLASIUS_STATUS_OK);
    }
}

TEST_CASE("mkl at ILP64 takes the _64 names of the file it finds", "[discovery][mkl]") {
    const auto root = freshRoot("mkl-ilp64");
    touch(root / "mklroot/lib/libmkl_rt.so.3");
    cfg::provider_choice word;
    word.from_default_search = false;
    word.stated.name = "mkl";
    word.effective = word.stated;
    word.preset = presets::Provider::Mkl;
    const auto c = candidatesFor(word, ILP64, Platform::LinuxX8664,
                                 contextFor(root,
                                            {
                                                {"MKLROOT", "@mklroot"},
    }));
    REQUIRE(c.size() == 1);
    CHECK(c.front().suffix == "_64");
    REQUIRE(c.front().fortran.has_value());
    CHECK(c.front().fortran->mangle("dgemm") == "dgemm_64");
}

TEST_CASE("armpl: $ARMPL_LIBRARIES, $ARMPL_DIR/lib, the apt directory, the highest armpl_*, then the loader; _mp by default",
          "[discovery][armpl]") {
    constexpr auto A64 = Platform::LinuxAarch64;
    constexpr auto serial = blasius::threading::serial;
    const std::vector<std::string> pair = {"libs/libarmpl_lp64_mp.so", "libs/libarmpl_lp64.so"};
    const Case cases[] = {
        {
         .name = "libraries",
         .word = "armpl",
         .platform = A64,
         .files = pair,
         .env = {{"ARMPL_LIBRARIES", "@libs"}, {"ARMPL_DIR", "@dir"}},
         .expect = "libs/libarmpl_lp64_mp.so",
         .kind = LocationKind::Env,
         },
        {
         .name = "libraries-serial",
         .word = "armpl",
         .platform = A64,
         .threading = serial,
         .files = pair,
         .env = {{"ARMPL_LIBRARIES", "@libs"}},
         .expect = "libs/libarmpl_lp64.so",
         .kind = LocationKind::Env,
         },
        {
         .name = "dir",
         .word = "armpl",
         .platform = A64,
         .files = {"dir/lib/libarmpl_lp64_mp.so", "opt/arm/arm-performance-libraries/lib/libarmpl_lp64_mp.so"},
         .env = {{"ARMPL_DIR", "@dir"}},
         .expect = "dir/lib/libarmpl_lp64_mp.so",
         .kind = LocationKind::Env,
         },
        {
         .name = "apt",
         .word = "armpl",
         .platform = A64,
         .files = {"opt/arm/arm-performance-libraries/lib/libarmpl_lp64_mp.so", "opt/arm/armpl_26.07_gcc/lib/libarmpl_lp64_mp.so"},
         .expect = "opt/arm/arm-performance-libraries/lib/libarmpl_lp64_mp.so",
         .kind = LocationKind::Dir,
         },
        {
         .name = "glob-highest",
         .word = "armpl",
         .platform = A64,
         .files =
                {
                    "opt/arm/armpl_24.10_gcc/lib/libarmpl_lp64_mp.so",
                    "opt/arm/armpl_26.07_gcc/lib/libarmpl_lp64_mp.so",
                    "opt/arm/armpl_9.1_gcc/lib/libarmpl_lp64_mp.so",
                }, .expect = "opt/arm/armpl_26.07_gcc/lib/libarmpl_lp64_mp.so",
         .kind = LocationKind::Dir,
         },
        {
         .name = "glob-highest-serial",
         .word = "armpl",
         .platform = A64,
         .threading = serial,
         .files =
                {
                    "opt/arm/armpl_24.10_gcc/lib/libarmpl_lp64.so",
                    "opt/arm/armpl_26.07_gcc/lib/libarmpl_lp64.so",
                    "opt/arm/armpl_26.07_gcc/lib/libarmpl_lp64_mp.so",
                }, .expect = "opt/arm/armpl_26.07_gcc/lib/libarmpl_lp64.so",
         .kind = LocationKind::Dir,
         },
        {
         .name = "mp-only-no-serial-fallback", // serial asked for, only _mp present: not found there
            .word = "armpl",
         .platform = A64,
         .threading = serial,
         .files = {"opt/arm/arm-performance-libraries/lib/libarmpl_lp64_mp.so"},
         .expect = "=libarmpl_lp64.so",
         .kind = LocationKind::Loader,
         },
        {.name = "loader", .word = "armpl", .platform = A64, .expect = "=libarmpl_lp64_mp.so", .kind = LocationKind::Loader},
        {
         .name = "loader-serial",
         .word = "armpl",
         .platform = A64,
         .threading = serial,
         .expect = "=libarmpl_lp64.so",
         .kind = LocationKind::Loader,
         },
        {
         .name = "ilp64",
         .word = "armpl",
         .platform = A64,
         .width = ILP64,
         .files = {"libs/libarmpl_ilp64_mp.so", "libs/libarmpl_lp64_mp.so"},
         .env = {{"ARMPL_LIBRARIES", "@libs"}},
         .expect = "libs/libarmpl_ilp64_mp.so",
         .kind = LocationKind::Env,
         },
        {.name = "not-on-x86_64", .word = "armpl", .files = pair, .env = {{"ARMPL_LIBRARIES", "@libs"}}},
        // macOS: the env vars and /opt/arm/armpl_*; no leaf name goes to the loader there.
        {
         .name = "macos",
         .word = "armpl",
         .platform = Platform::MacosArm64,
         .files = {"opt/arm/armpl_26.07_flang-22/lib/libarmpl_lp64_mp.dylib"},
         .expect = "opt/arm/armpl_26.07_flang-22/lib/libarmpl_lp64_mp.dylib",
         .kind = LocationKind::Dir,
         },
        {.name = "macos-nothing", .word = "armpl", .platform = Platform::MacosArm64},
    };
    for (const auto& c : cases) {
        runCase(c);
    }
}

TEST_CASE("armpl: the _mp file asks for its OpenMP runtime to be preloaded, the serial file never does; macOS names a fallback",
          "[discovery][armpl][preload]") {
    const auto choiceFor = [](blasius::threading threading) {
        cfg::provider_choice word;
        word.from_default_search = false;
        word.stated.name = "armpl";
        word.stated.threading = threading;
        word.effective = word.stated;
        word.preset = presets::Provider::Armpl;
        return word;
    };

    // Linux: _mp by default, with the preload; no fallback to the serial file.
    const auto linux_root = freshRoot("armpl-preload-linux");
    touch(linux_root / "libs/libarmpl_lp64_mp.so");
    touch(linux_root / "libs/libarmpl_lp64.so");
    const auto linux_ctx = contextFor(linux_root,
                                      {
                                          {"ARMPL_LIBRARIES", "@libs"},
    });
    const auto threaded = candidatesFor(choiceFor(blasius::threading::unset), LP64, Platform::LinuxAarch64, linux_ctx);
    REQUIRE(threaded.size() == 1);
    CHECK(threaded.front().lib_path == (linux_root / "libs/libarmpl_lp64_mp.so").string());
    CHECK(threaded.front().preload_runtime);
    CHECK(threaded.front().serial_fallback.empty());

    // threading=serial: the serial file, and nothing to preload.
    const auto serial = candidatesFor(choiceFor(blasius::threading::serial), LP64, Platform::LinuxAarch64, linux_ctx);
    REQUIRE(serial.size() == 1);
    CHECK(serial.front().lib_path == (linux_root / "libs/libarmpl_lp64.so").string());
    CHECK_FALSE(serial.front().preload_runtime);
    CHECK(serial.front().serial_fallback.empty());

    // macOS: the same, and where the runtime cannot be preloaded, the serial dylib next to it.
    const auto mac_root = freshRoot("armpl-preload-macos");
    touch(mac_root / "libs/libarmpl_lp64_mp.dylib");
    touch(mac_root / "libs/libarmpl_lp64.dylib");
    touch(mac_root / "other/libarmpl_lp64.dylib");
    const auto mac_ctx = contextFor(mac_root,
                                    {
                                        {"ARMPL_LIBRARIES", "@libs"},
    });
    const auto mac = candidatesFor(choiceFor(blasius::threading::unset), LP64, Platform::MacosArm64, mac_ctx);
    REQUIRE(mac.size() == 1);
    CHECK(mac.front().preload_runtime);
    CHECK(mac.front().serial_fallback == (mac_root / "libs/libarmpl_lp64.dylib").string());
    const auto mac_serial = candidatesFor(choiceFor(blasius::threading::serial), LP64, Platform::MacosArm64, mac_ctx);
    REQUIRE(mac_serial.size() == 1);
    CHECK_FALSE(mac_serial.front().preload_runtime);
    CHECK(mac_serial.front().serial_fallback.empty());
}

TEST_CASE("aocl: $AOCL_ROOT, then AMD's trees (gcc before aocc, highest version), then ~/aocl; MT by default", "[discovery][aocl]") {
    constexpr auto serial = blasius::threading::serial;
    const std::vector<std::string> amd = {
        "opt/AMD/aocl/aocl-linux-aocc-5.3.0/aocc/MT/lib_LP64/libflame.so",
        "opt/AMD/aocl/aocl-linux-gcc-5.1.0/gcc/MT/lib_LP64/libflame.so",
        "opt/AMD/aocl/aocl-linux-gcc-5.3.0/gcc/MT/lib_LP64/libflame.so",
        "opt/AMD/aocl/aocl-linux-gcc-5.3.0/gcc/ST/lib_LP64/libflame.so",
    };
    const Case cases[] = {
        {
         .name = "root",
         .word = "aocl",
         .files = {"aoclroot/lib_LP64/libflame.so", amd[2]},
         .env = {{"AOCL_ROOT", "@aoclroot"}},
         .expect = "aoclroot/lib_LP64/libflame.so",
         .kind = LocationKind::Env,
         },
        {.name = "gcc-highest-mt", .word = "aocl", .files = amd, .expect = amd[2], .kind = LocationKind::Dir},
        {.name = "gcc-highest-st", .word = "aocl", .threading = serial, .files = amd, .expect = amd[3], .kind = LocationKind::Dir},
        {.name = "aocc-when-no-gcc", .word = "aocl", .files = {amd[0]}, .expect = amd[0], .kind = LocationKind::Dir},
        {
         .name = "home",
         .word = "aocl",
         .files = {"home/u/aocl/5.3.0/gcc/MT/lib_LP64/libflame.so", "home/u/aocl/5.3.0/gcc/ST/lib_LP64/libflame.so"},
         .env = {{"HOME", "@home/u"}},
         .expect = "home/u/aocl/5.3.0/gcc/MT/lib_LP64/libflame.so",
         .kind = LocationKind::Dir,
         },
        {
         .name = "home-serial",
         .word = "aocl",
         .threading = serial,
         .files = {"home/u/aocl/5.3.0/gcc/MT/lib_LP64/libflame.so", "home/u/aocl/5.3.0/gcc/ST/lib_LP64/libflame.so"},
         .env = {{"HOME", "@home/u"}},
         .expect = "home/u/aocl/5.3.0/gcc/ST/lib_LP64/libflame.so",
         .kind = LocationKind::Dir,
         },
        {
         .name = "ilp64-directory",
         .word = "aocl",
         .width = ILP64,
         .files = {"aoclroot/lib_LP64/libflame.so", "aoclroot/lib_ILP64/libflame.so"},
         .env = {{"AOCL_ROOT", "@aoclroot"}},
         .expect = "aoclroot/lib_ILP64/libflame.so",
         .kind = LocationKind::Env,
         },
        {.name = "nothing", .word = "aocl"}, // no loader name for aocl (ADR 0007)
    };
    for (const auto& c : cases) {
        runCase(c);
    }
}

TEST_CASE("openblas: the Homebrew keg on macOS, else the loader names, run-time soname first", "[discovery][openblas]") {
    const Case cases[] = {
        {.name = "linux-loader", .word = "openblas", .expect = "=libopenblas.so.0", .kind = LocationKind::Loader},
        {.name = "linux-loader-ilp64", .word = "openblas", .width = ILP64, .expect = "=libopenblas64_.so.0", .kind = LocationKind::Loader},
        {
         .name = "keg",
         .word = "openblas",
         .platform = Platform::MacosArm64,
         .files = {"opt/homebrew/opt/openblas/lib/libopenblas.dylib"},
         .expect = "opt/homebrew/opt/openblas/lib/libopenblas.dylib",
         .kind = LocationKind::Keg,
         },
        {
         .name = "keg-intel",
         .word = "openblas",
         .platform = Platform::MacosX8664,
         .files = {"usr/local/opt/openblas/lib/libopenblas.dylib"},
         .expect = "usr/local/opt/openblas/lib/libopenblas.dylib",
         .kind = LocationKind::Keg,
         },
        {.name = "no-keg", .word = "openblas", .platform = Platform::MacosArm64},
    };
    for (const auto& c : cases) {
        runCase(c);
    }

    // ILP64 on Linux: both manglings are tried at load, 64_ first.
    const auto r = discover(presets::Provider::Openblas, Platform::LinuxX8664, ILP64, {}, contextFor(freshRoot("openblas-ilp64"), {}));
    std::vector<std::string> suffixes;
    suffixes.reserve(r.found.size());
    for (const auto& f : r.found) {
        suffixes.emplace_back(f.artifact->mangling.c_suffix);
    }
    REQUIRE(suffixes.size() == 6);
    CHECK(suffixes.front() == "64_");
    CHECK(suffixes.back().empty());
    CHECK(r.found[2].path == "libopenblas_64.so.0");
}

TEST_CASE("netlib: the loader names", "[discovery][netlib]") {
    const Case cases[] = {
        {.name = "loader", .word = "netlib", .expect = "=libcblas.so", .kind = LocationKind::Loader},
        {.name = "loader-ilp64", .word = "netlib", .width = ILP64, .expect = "=libcblas64.so", .kind = LocationKind::Loader},
        {.name = "not-on-macos", .word = "netlib", .platform = Platform::MacosArm64},
    };
    for (const auto& c : cases) {
        runCase(c);
    }
}

TEST_CASE("accelerate: the framework path, handed to dlopen as it is, never stat'd", "[discovery][accelerate]") {
    const Case cases[] = {
        {
         .name = "framework",
         .word = "accelerate",
         .platform = Platform::MacosArm64,
         .expect = "=/System/Library/Frameworks/Accelerate.framework/Accelerate",
         .kind = LocationKind::Loader,
         },
        {
         .name = "framework-ilp64",
         .word = "accelerate",
         .platform = Platform::MacosArm64,
         .width = ILP64,
         .expect = "=/System/Library/Frameworks/Accelerate.framework/Accelerate",
         .kind = LocationKind::Loader,
         },
        {
         .name = "intel-mac",
         .word = "accelerate",
         .platform = Platform::MacosX8664,
         .expect = "=/System/Library/Frameworks/Accelerate.framework/Accelerate",
         .kind = LocationKind::Loader,
         },
        {.name = "not-on-linux", .word = "accelerate"},
    };
    for (const auto& c : cases) {
        runCase(c);
    }
    const auto r = discover(presets::Provider::Accelerate, Platform::MacosArm64, ILP64, {}, contextFor(freshRoot("acc"), {}));
    REQUIRE_FALSE(r.found.empty());
    CHECK(r.found.front().artifact->mangling.c_suffix == "$NEWLAPACK$ILP64");
}

TEST_CASE("scipy-openblas: only the lib dir the Python package hands in", "[discovery][scipy-openblas]") {
    const auto root = freshRoot("scipy");
    touch(root / "wheel32/lib/libscipy_openblas.so");
    touch(root / "wheel64/lib/libscipy_openblas64_.so");
    auto ctx = contextFor(root, {});
    // Nothing handed in: nothing found (no loader name, no install dir).
    CHECK(discover(presets::Provider::ScipyOpenblas, Platform::LinuxX8664, LP64, {}, ctx).found.empty());

    // Through the private C entry point the Python package calls.
    REQUIRE(blasius_private_set_discovery_dir("scipy-openblas", BLASIUS_WIDTH_LP64, (root / "wheel32/lib").c_str()) == BLASIUS_STATUS_OK);
    REQUIRE(blasius_private_set_discovery_dir("scipy-openblas", BLASIUS_WIDTH_ILP64, (root / "wheel64/lib").c_str()) == BLASIUS_STATUS_OK);
    ctx.binding = nullptr; // the process's directories
    const auto lp = discover(presets::Provider::ScipyOpenblas, Platform::LinuxX8664, LP64, {}, ctx);
    REQUIRE(lp.found.size() == 1);
    CHECK(lp.found.front().path == (root / "wheel32/lib/libscipy_openblas.so").string());
    CHECK(lp.found.front().kind == LocationKind::Binding);
    const auto il = discover(presets::Provider::ScipyOpenblas, Platform::LinuxX8664, ILP64, {}, ctx);
    REQUIRE(il.found.size() == 1);
    CHECK(il.found.front().path == (root / "wheel64/lib/libscipy_openblas64_.so").string());
    CHECK(il.found.front().artifact->mangling.c_prefix == "scipy_");
    CHECK(il.found.front().artifact->mangling.c_suffix == "64_");

    // Refused: a word that takes no such directory, a relative one, no word, a bad width.
    CHECK(blasius_private_set_discovery_dir("aocl", BLASIUS_WIDTH_LP64, "/opt/x") == BLASIUS_STATUS_BAD_VALUE);
    CHECK(blasius_private_set_discovery_dir("scipy-openblas", BLASIUS_WIDTH_LP64, "relative/lib") == BLASIUS_STATUS_BAD_VALUE);
    CHECK(blasius_private_set_discovery_dir("scipy-openblas", BLASIUS_WIDTH_LP64, "") == BLASIUS_STATUS_BAD_VALUE);
    CHECK(blasius_private_set_discovery_dir(nullptr, BLASIUS_WIDTH_LP64, "/opt/x") == BLASIUS_STATUS_BAD_VALUE);
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): an out-of-range width is the case under test
    CHECK(blasius_private_set_discovery_dir("scipy-openblas", static_cast<blasius_width>(7), "/opt/x") == BLASIUS_STATUS_BAD_VALUE);
    CHECK(bindingDir("scipy-openblas", LP64) == (root / "wheel32/lib").string());

    // NULL forgets it.
    REQUIRE(blasius_private_set_discovery_dir("scipy-openblas", BLASIUS_WIDTH_LP64, nullptr) == BLASIUS_STATUS_OK);
    REQUIRE(blasius_private_set_discovery_dir("scipy-openblas", BLASIUS_WIDTH_ILP64, nullptr) == BLASIUS_STATUS_OK);
    CHECK(discover(presets::Provider::ScipyOpenblas, Platform::LinuxX8664, LP64, {}, ctx).found.empty());
}

TEST_CASE("A vendor variable read through a secure_env that returns nothing, as setuid, is ignored", "[discovery][secure]") {
    const auto root = freshRoot("secure");
    touch(root / "mklroot/lib/libmkl_rt.so.3");
    touch(root / "armlibs/libarmpl_lp64_mp.so");
    ::setenv("MKLROOT", (root / "mklroot").c_str(), 1);
    ::setenv("ARMPL_LIBRARIES", (root / "armlibs").c_str(), 1);
    DiscoveryContext ctx; // the default reader: secure_env
    ctx.root = root;
    ctx.loader = false;

    const auto found = discover(presets::Provider::Mkl, Platform::LinuxX8664, LP64, {}, ctx);
    REQUIRE(found.found.size() == 1);
    CHECK(found.found.front().kind == LocationKind::Env);

    {
        const std::scoped_lock lk(g_mu);
        g_secure = true;
    }
    const auto mkl = discover(presets::Provider::Mkl, Platform::LinuxX8664, LP64, {}, ctx);
    const auto armpl = discover(presets::Provider::Armpl, Platform::LinuxAarch64, LP64, {}, ctx);
    // Through a resolver with the default reader too, as a DispatchTable reads it.
    cfg::resolver r{};
    const char* via_resolver = r.env("MKLROOT");
    {
        const std::scoped_lock lk(g_mu);
        g_secure = false;
    }
    ::unsetenv("MKLROOT");
    ::unsetenv("ARMPL_LIBRARIES");

    CHECK(mkl.found.empty());
    REQUIRE_FALSE(mkl.searched.empty());
    CHECK(mkl.searched.front() == "$MKLROOT/lib (unset)");
    CHECK(armpl.found.empty());
    CHECK(via_resolver == nullptr);
}

TEST_CASE("Where discovery looked is reported for a Warning", "[discovery]") {
    const auto root = freshRoot("searched");
    auto ctx = contextFor(root, {});
    ctx.loader = false;
    cfg::provider_choice word;
    word.from_default_search = false;
    word.stated.name = "mkl";
    word.effective = word.stated;
    word.preset = presets::Provider::Mkl;
    CHECK(searchedFor(word, LP64, Platform::LinuxX8664, ctx) ==
          "searched $MKLROOT/lib (unset), lib dir from the Python package (none handed in), /opt/intel/oneapi/mkl/latest/lib, no loader "
          "search");
    CHECK(searchedFor(word, LP64, Platform::LinuxAarch64, ctx) == "not offered on this platform");
}

TEST_CASE("Version order: digit runs by value", "[discovery][version]") {
    CHECK(versionLess("libmkl_rt.so.2", "libmkl_rt.so.3"));
    CHECK(versionLess("libmkl_rt.so", "libmkl_rt.so.2"));
    CHECK(versionLess("armpl_24.10", "armpl_26.07"));
    CHECK(versionLess("armpl_9.1", "armpl_24.10"));
    CHECK(versionLess("aocl-linux-gcc-5.1.0", "aocl-linux-gcc-5.3.0"));
    CHECK(versionLess("a-5.9", "a-5.10"));
    CHECK_FALSE(versionLess("libmkl_rt.so.3", "libmkl_rt.so.3"));
    CHECK_FALSE(versionLess("armpl_26.07", "armpl_24.10"));
    // Equal by value, different text: a fixed order either way, never both.
    CHECK(versionLess("x01", "x1") != versionLess("x1", "x01"));
}
// NOLINTEND(concurrency-mt-unsafe)
// NOLINTEND(bugprone-unchecked-optional-access)
