// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_dynamic_loader.cpp
 * @brief Tests of DLMgr (dynamic_loader.hpp): construction, and opening a
 *        library and finding its symbols; and of the dl:: wrapper (dl.hpp) it uses.
 */
#include <catch2/catch_test_macros.hpp>
#include <string_view>

#include "dl.hpp"
#include "dynamic_loader.hpp"

// A library every process can open, with `cos` in it.
#ifdef __APPLE__
static constexpr const char* libm = "/usr/lib/libSystem.B.dylib";
#elif !defined(_WIN32)
static constexpr const char* libm = "libm.so.6";
#endif

TEST_CASE("DLMgr", "[DLMgr]") {
    SECTION("Default constructibility") { REQUIRE(std::is_constructible_v<DLMgr>); }

#ifndef _WIN32
    SECTION("Load and resolve a symbol from libm") {
        DLMgr mgr;
        REQUIRE(mgr.loadLibrary(libm) != nullptr);

        auto* sym = mgr.loadFunc("cos");
        REQUIRE(sym != nullptr);

        auto* cos_fn = reinterpret_cast<double (*)(double)>(sym);
        REQUIRE(cos_fn(0.0) == 1.0);
    }

    SECTION("Missing library yields a null handle") {
        DLMgr mgr;
        REQUIRE(mgr.loadLibrary("libblasius_no_such_lib.so") == nullptr);
    }
#endif
}

#ifndef _WIN32
TEST_CASE("dl:: wrapper: one success convention", "[DLMgr][dl]") {
    namespace dl = blasius::detail::dl;

    SECTION("open, sym, close") {
        dl::Handle h = dl::open(libm, RTLD_LAZY | RTLD_LOCAL);
        REQUIRE(h != nullptr);
        REQUIRE(dl::sym(h, "cos") != nullptr);
        REQUIRE(dl::sym(h, "blasius_no_such_symbol") == nullptr);
        REQUIRE(dl::close(h)); // true on success, whatever the platform's own convention
    }

    SECTION("A failed open is null and last_error says why") {
        (void)dl::last_error(); // clear any earlier error
        REQUIRE(dl::open("libblasius_no_such_lib.so", RTLD_LAZY | RTLD_LOCAL) == nullptr);
        const char* msg = dl::last_error();
        REQUIRE(msg != nullptr);
        REQUIRE(std::string_view{msg}.find("libblasius_no_such_lib.so") != std::string_view::npos);
    }

    SECTION("loaded_path") {
        REQUIRE(dl::loaded_path(nullptr) == nullptr);
#ifdef __linux__
        // A leaf name becomes the file the loader's search found.
        dl::Handle h = dl::open("libm.so.6", RTLD_LAZY | RTLD_LOCAL);
        REQUIRE(h != nullptr);
        const char* path = dl::loaded_path(h);
        REQUIRE(path != nullptr);
        REQUIRE(std::string_view{path}.find('/') != std::string_view::npos);
        REQUIRE(std::string_view{path}.ends_with("libm.so.6"));
        REQUIRE(dl::close(h));
#endif
    }
}
#endif
