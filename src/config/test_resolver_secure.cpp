// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_resolver_secure.cpp
 * @brief Every BLASIUS_* read goes through secure_getenv.
 *
 * This executable defines its own secure_getenv, which the resolver links
 * against instead of libc's, to stand in for a setuid or setgid process (where
 * libc's returns null) and to record which names were read. macOS has no
 * secure_getenv: there the resolver asks issetugid() before getenv(), so this
 * executable defines both of those.
 */
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <mutex>
#include <set>
#include <string>

#include "resolver.hpp"
#include "test_helpers.hpp"

namespace {
std::mutex g_mu;
bool g_secure = false; // pretend AT_SECURE is set
// A function-local static: secure_getenv can be called before this file's statics exist.
std::set<std::string>& names() {
    static std::set<std::string> n;
    return n;
}
} // namespace

#ifdef __APPLE__
extern "C" int issetugid() {
    const std::scoped_lock lk(g_mu);
    return g_secure ? 1 : 0;
}

extern "C" char* getenv(const char* name) {
    static auto* const real = reinterpret_cast<char* (*)(const char*)>(dlsym(RTLD_NEXT, "getenv"));
    {
        const std::scoped_lock lk(g_mu);
        names().insert(name);
    }
    return real(name);
}
#else
extern "C" char* secure_getenv(const char* name) noexcept {
    {
        const std::scoped_lock lk(g_mu);
        names().insert(name);
        if (g_secure && std::strncmp(name, "BLASIUS_", 8) == 0) { return nullptr; }
    }
    static auto* const real = reinterpret_cast<char* (*)(const char*)>(dlsym(RTLD_NEXT, "secure_getenv"));
    return real(name);
}
#endif

using namespace blasius::config;

namespace {
struct env_set {
    explicit env_set(const std::string& cfg) {
        blasius::test::setEnv("BLASIUS_CONFIG", cfg);
        blasius::test::setEnv("BLASIUS_THREADS", "7");
        blasius::test::setEnv("BLASIUS_DENSE_LP64_PROVIDER", "mkl");
        blasius::test::setEnv("BLASIUS_BLAS_LIB", "/p/libold.so");
        blasius::test::setEnv("BLASIUS_INDEX_WIDTH", "ilp64");
    }
    env_set(const env_set&) = delete;
    env_set& operator=(const env_set&) = delete;
    env_set(env_set&&) = delete;
    env_set& operator=(env_set&&) = delete;
    ~env_set() {
        for (const char* n :
             {"BLASIUS_CONFIG", "BLASIUS_THREADS", "BLASIUS_DENSE_LP64_PROVIDER", "BLASIUS_BLAS_LIB", "BLASIUS_INDEX_WIDTH"}) {
            blasius::test::unsetEnv(n);
        }
    }
};
} // namespace

TEST_CASE("the default reader uses secure_getenv for every BLASIUS_* name", "[resolver][secure]") {
    const std::string cfg = std::string(BLASIUS_TEST_TMP_DIR) + "/secure.toml";
    std::ofstream(cfg) << "on_missing = \"abort\"\n";
    env_set env(cfg);

    {
        const std::scoped_lock lk(g_mu);
        g_secure = false;
        names().clear();
    }
    {
        resolver_options o;
        o.sink = [](const log_entry&) {};
        resolver r(std::move(o));
        const auto p = r.process_view();
        CHECK(p.threads.value == 7);
        CHECK(p.on_missing.value == on_missing::abort);
        CHECK(r.view(surface::dense, width::lp64).provider.stated.to_string() == "mkl");
    }
    {
        const std::scoped_lock lk(g_mu);
        for (const char* n : {
                 "BLASIUS_CONFIG",
                 "BLASIUS_THREADS",
                 "BLASIUS_DENSE_LP64_PROVIDER",
                 "BLASIUS_BLAS_LIB",
                 "BLASIUS_INDEX_WIDTH",
                 "BLASIUS_THREADING",
                 "BLASIUS_SPARSE_BACKEND",
             }) {
            INFO(n);
            CHECK(names().count(n) == 1);
        }
    }

    // Now as a setuid process: BLASius env, BLASIUS_CONFIG included, is ignored.
    {
        const std::scoped_lock lk(g_mu);
        g_secure = true;
    }
    {
        resolver_options o;
        o.sink = [](const log_entry&) {};
        resolver r(std::move(o));
        const auto p = r.process_view();
        CHECK_FALSE(p.threads.value.has_value());
        CHECK(p.on_missing.value == on_missing::baseline);
        CHECK(p.default_width.value == width::lp64);
        CHECK_FALSE(r.view(surface::dense, width::lp64).provider.stated.has_identity());
    }
    {
        const std::scoped_lock lk(g_mu);
        g_secure = false;
    }
}
