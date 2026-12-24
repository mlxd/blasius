// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_provider_spec.cpp
 * @brief Tests of the Provider spec grammar against the corpus
 *        (src/config/corpus): statuses, the parse-format-parse round trip,
 *        the C layer agreeing with C++, and buffer sizes.
 */
#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "provider_spec.hpp"

using namespace blasius;

namespace {

struct corpus_line {
    std::string expect; // status name, "linux:" stripped
    bool lib_dependent;
    std::string text;
};

std::vector<corpus_line> load_corpus() {
    std::ifstream in(BLASIUS_SPEC_CORPUS);
    REQUIRE(in.good());
    std::vector<corpus_line> lines;
    std::string raw;
    while (std::getline(in, raw)) {
        if (raw.empty() || raw[0] == '#') { continue; }
        const auto tab = raw.find('\t');
        // A line with no tab has empty spec text (editors strip the trailing tab).
        corpus_line l{.expect = raw.substr(0, tab), .lib_dependent = false, .text = tab == std::string::npos ? "" : raw.substr(tab + 1)};
        if (l.expect.starts_with("linux:")) {
            l.expect.erase(0, 6);
            l.lib_dependent = true;
        }
        lines.push_back(std::move(l));
    }
    return lines;
}

const char* name_of(status s) {
    switch (s) {
        case status::ok: return "ok";
        case status::incomplete_identity: return "incomplete_identity";
        case status::unknown_key: return "unknown_key";
        case status::bad_value: return "bad_value";
        case status::buffer_too_small: return "buffer_too_small";
        case status::shadowed: return "shadowed";
        case status::already_resolved: return "already_resolved";
    }
    return "?";
}

/** @brief ok, or the error of a result. */
template <class T>
status status_of(const expected<T, status>& r) {
    return r ? status::ok : r.error();
}

} // namespace

TEST_CASE("corpus: statuses and parse -> to_string -> parse round trip", "[provider_spec]") {
    const auto lines = load_corpus();
    REQUIRE(lines.size() > 50);
    for (const auto& l : lines) {
        INFO("spec: " << l.text);
        const std::string expect = (l.lib_dependent && !lib_key_supported) ? "bad_value" : l.expect;

        std::string storage1;
        const auto first = provider_spec::parse(l.text, storage1);
        REQUIRE(std::string(name_of(status_of(first))) == expect);
        if (!first) { continue; }

        const std::string text = first->to_string();
        REQUIRE_FALSE(text.empty());
        std::string storage2;
        const auto second = provider_spec::parse(text, storage2);
        REQUIRE(second.has_value());
        REQUIRE(*first == *second);
        REQUIRE(second->to_string() == text); // canonical form is a fixed point
    }
}

TEST_CASE("corpus: the C layer agrees with C++", "[provider_spec]") {
    for (const auto& l : load_corpus()) {
        INFO("spec: " << l.text);
        std::vector<char> storage(l.text.size() + 1);
        blasius_provider_spec c{};
        std::size_t needed = 0;
        const auto cst = blasius_provider_spec_parse(l.text.c_str(), &c, storage.data(), storage.size(), &needed);

        std::string cpp_storage;
        const auto cpp = provider_spec::parse(l.text, cpp_storage);
        REQUIRE(static_cast<int>(cst) == static_cast<int>(status_of(cpp)));
        if (!cpp) { continue; }

        char buf[512];
        std::size_t need_fmt = 0;
        REQUIRE(blasius_provider_spec_format(&c, buf, sizeof buf, &need_fmt) == BLASIUS_STATUS_OK);
        REQUIRE(std::string(buf) == cpp->to_string());
        REQUIRE(need_fmt == std::strlen(buf) + 1);
    }
}

TEST_CASE("fields land where the grammar says", "[provider_spec]") {
    provider_spec s;
    std::string storage;
    // Parse into `s`, keeping it unchanged on an error.
    const auto parse = [&](std::string_view text) {
        const auto r = provider_spec::parse(text, storage);
        if (r) { s = *r; }
        return status_of(r);
    };

    SECTION("a word with keys") {
        REQUIRE(parse("mkl,threading=serial,omp=intel,lapacke=auto") == status::ok);
        REQUIRE(s.name == "mkl");
        REQUIRE_FALSE(is_set(s.path));
        REQUIRE_FALSE(is_set(s.lib));
        REQUIRE(s.threading == threading::serial);
        REQUIRE(s.omp == omp::intel);
        REQUIRE(s.lapacke == lapacke::auto_);
        REQUIRE(s.binding == binding::unset);
        REQUIRE(s.backend == backend::unset);
        REQUIRE(s.fortran_returns == fortran_returns::unset);
        REQUIRE_FALSE(is_set(s.prefix));
    }

    SECTION("the Fortran return convention") {
        REQUIRE(parse("/opt/lib/libg77lapack.so,fortran_returns=f2c") == status::ok);
        REQUIRE(s.fortran_returns == fortran_returns::f2c);
        REQUIRE(s.to_string() == "/opt/lib/libg77lapack.so,fortran_returns=f2c");
        REQUIRE(parse("mkl,fortran_returns=intel") == status::ok);
        REQUIRE(s.fortran_returns == fortran_returns::intel);
        REQUIRE(parse("mkl,fortran_returns=gnu") == status::ok);
        REQUIRE(s.fortran_returns == fortran_returns::gnu);
        REQUIRE(parse("mkl,fortran_returns=g77") == status::bad_value);
    }

    SECTION("cblas") {
        REQUIRE(parse("mkl") == status::ok);
        REQUIRE(s.cblas == cblas::unset);
        const auto round_trips = [&](const std::string& word, cblas value) {
            REQUIRE(parse("mkl,cblas=" + word) == status::ok);
            REQUIRE(s.cblas == value);
            REQUIRE(s.to_string() == "mkl,cblas=" + word);
        };
        round_trips("auto", cblas::auto_);
        round_trips("native", cblas::native);
        round_trips("adapter", cblas::adapter);
        REQUIRE(parse("auto,lapacke=adapter,cblas=native") == status::ok);
        REQUIRE(s.lapacke == lapacke::adapter);
        REQUIRE(s.cblas == cblas::native);
        REQUIRE(parse("mkl,cblas=auto_") == status::bad_value);
        REQUIRE(parse("mkl,cblas=") == status::bad_value);
        REQUIRE(parse("mkl,cblas=native,cblas=adapter") == status::bad_value);
    }

    SECTION("a path with an escaped comma and all mangling keys") {
        REQUIRE(parse("/opt/a\\,b/libx.so,prefix=p_,suffix=64_,fortran_prefix=fp,fortran_suffix=_s") == status::ok);
        REQUIRE(s.path == "/opt/a,b/libx.so");
        REQUIRE_FALSE(is_set(s.name));
        REQUIRE(s.prefix == "p_");
        REQUIRE(s.suffix == "64_");
        REQUIRE(s.fortran_prefix == "fp");
        REQUIRE(s.fortran_suffix == "_s");
    }

    SECTION("an empty value is stated, an absent one is not") {
        REQUIRE(parse("mkl,prefix=") == status::ok);
        REQUIRE(is_set(s.prefix));
        REQUIRE(s.prefix.empty());
        REQUIRE_FALSE(is_set(s.suffix));
        REQUIRE(s.to_string() == "mkl,prefix=");
    }

    SECTION("the parser is syntax only: auto with a decoration key parses, and the resolver refuses it") {
        REQUIRE(parse("auto,suffix=64_") == status::ok);
        REQUIRE(s.name == "auto");
        REQUIRE(parse("/some/path.so") == status::ok);
    }

    SECTION("a failed parse gives an error and no spec") {
        REQUIRE(parse("mkl") == status::ok);
        const auto r = provider_spec::parse("mkl,threading=bogus", storage);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error() == status::bad_value);
    }

    SECTION("control characters and NUL are refused") {
        REQUIRE(parse("mkl,prefix=a\tb") == status::bad_value);
        REQUIRE(parse("mkl,prefix=a\nb") == status::bad_value);
        REQUIRE(parse(std::string_view("mkl,prefix=a\0b", 14)) == status::bad_value);
        REQUIRE(parse(std::string_view("mkl\0", 4)) == status::bad_value);
    }
}

TEST_CASE("lib= is Linux-only", "[provider_spec]") {
    std::string storage;
    const auto s = provider_spec::parse("lib=libopenblas.so.0", storage);
#ifdef __APPLE__
    // dyld searches the working directory for a bare name.
    REQUIRE(status_of(s) == status::bad_value);
    REQUIRE_FALSE(lib_key_supported);
#else
    REQUIRE(s.has_value());
    REQUIRE(s->lib == "libopenblas.so.0");
    REQUIRE_FALSE(is_set(s->name));
    REQUIRE_FALSE(is_set(s->path));
    REQUIRE(lib_key_supported);
#endif
}

TEST_CASE("format from a typed spec", "[provider_spec]") {
    SECTION("designated initialisers, canonical key order") {
        provider_spec s{.name = "mkl", .suffix = "_64", .omp = omp::intel, .threading = threading::serial};
        // Field order in the struct is name, path, lib, prefix, ... , binding, lapacke, omp, threading.
        REQUIRE(s.to_string() == "mkl,suffix=_64,omp=intel,threading=serial");
    }

    SECTION("fortran_returns and cblas are written last") {
        const provider_spec s{.name = "mkl", .lapacke = lapacke::adapter, .fortran_returns = fortran_returns::f2c, .cblas = cblas::native};
        REQUIRE(s.to_string() == "mkl,lapacke=adapter,fortran_returns=f2c,cblas=native");
        provider_spec bad{.name = "mkl"};
        // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): an out-of-range value is the case under test
        bad.fortran_returns = static_cast<fortran_returns>(42);
        REQUIRE(bad.format().error() == status::bad_value);
        provider_spec bad_cblas{.name = "mkl"};
        // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): an out-of-range value is the case under test
        bad_cblas.cblas = static_cast<cblas>(42);
        REQUIRE(bad_cblas.format().error() == status::bad_value);
    }

    SECTION("a comma in a string is escaped") {
        provider_spec s;
        s.path = "/a,b/c.so";
        s.prefix = "x,y";
        REQUIRE(s.to_string() == "/a\\,b/c.so,prefix=x\\,y");
    }

    SECTION("status for specs that can not be written") {
        provider_spec none;
        REQUIRE(none.format().error() == status::incomplete_identity);
        REQUIRE(none.to_string().empty());

        provider_spec two;
        two.name = "mkl";
        two.path = "/x/y.so";
        REQUIRE(two.format().error() == status::bad_value);

        provider_spec bad_name;
        bad_name.name = "not a word";
        REQUIRE(bad_name.format().error() == status::bad_value);

        provider_spec bad_path;
        bad_path.path = "no-slash";
        REQUIRE(bad_path.format().error() == status::bad_value);

        provider_spec trailing;
        trailing.name = "mkl";
        trailing.prefix = "a\\";
        REQUIRE(trailing.format().error() == status::bad_value);
        REQUIRE(trailing.to_string().empty());
    }
}

TEST_CASE("C buffers report the size they need", "[provider_spec]") {
    SECTION("parse") {
        const char* text = "/opt/lib/libx.so,suffix=64_";
        blasius_provider_spec c{};
        std::size_t needed = 0;

        char tiny[4];
        REQUIRE(blasius_provider_spec_parse(text, &c, tiny, sizeof tiny, &needed) == BLASIUS_STATUS_BUFFER_TOO_SMALL);
        REQUIRE(c.path == nullptr); // zeroed on failure
        REQUIRE(needed == std::strlen("/opt/lib/libx.so") + 1 + std::strlen("64_") + 1);

        std::vector<char> exact(needed);
        REQUIRE(blasius_provider_spec_parse(text, &c, exact.data(), exact.size(), nullptr) == BLASIUS_STATUS_OK);
        REQUIRE(std::strcmp(c.path, "/opt/lib/libx.so") == 0);
        REQUIRE(std::strcmp(c.suffix, "64_") == 0);
        REQUIRE(c.name == nullptr);
        REQUIRE(c.prefix == nullptr);

        // strlen + 1 is always enough.
        std::vector<char> bound(std::strlen(text) + 1);
        REQUIRE(blasius_provider_spec_parse(text, &c, bound.data(), bound.size(), nullptr) == BLASIUS_STATUS_OK);

        // A sizing call: no buffer at all.
        REQUIRE(blasius_provider_spec_parse(text, &c, nullptr, 0, &needed) == BLASIUS_STATUS_BUFFER_TOO_SMALL);
        REQUIRE(needed == exact.size());
    }

    SECTION("parse of NULL text and bad arguments") {
        blasius_provider_spec c{};
        char buf[8];
        REQUIRE(blasius_provider_spec_parse(nullptr, &c, buf, sizeof buf, nullptr) == BLASIUS_STATUS_INCOMPLETE_IDENTITY);
        REQUIRE(blasius_provider_spec_parse("mkl", nullptr, buf, sizeof buf, nullptr) == BLASIUS_STATUS_BAD_VALUE);
    }

    SECTION("format") {
        blasius_provider_spec c{};
        c.name = "mkl";
        c.threading = BLASIUS_THREADING_SERIAL;
        std::size_t needed = 0;

        char tiny[5] = {'x', 'x', 'x', 'x', 'x'};
        REQUIRE(blasius_provider_spec_format(&c, tiny, sizeof tiny, &needed) == BLASIUS_STATUS_BUFFER_TOO_SMALL);
        REQUIRE(needed == std::strlen("mkl,threading=serial") + 1);
        REQUIRE(tiny[0] == '\0');

        REQUIRE(blasius_provider_spec_format(&c, nullptr, 0, &needed) == BLASIUS_STATUS_BUFFER_TOO_SMALL);
        std::vector<char> out(needed);
        REQUIRE(blasius_provider_spec_format(&c, out.data(), out.size(), nullptr) == BLASIUS_STATUS_OK);
        REQUIRE(std::string(out.data()) == "mkl,threading=serial");

        blasius_provider_spec none{};
        REQUIRE(blasius_provider_spec_format(&none, out.data(), out.size(), nullptr) == BLASIUS_STATUS_INCOMPLETE_IDENTITY);
        REQUIRE(blasius_provider_spec_format(nullptr, out.data(), out.size(), nullptr) == BLASIUS_STATUS_BAD_VALUE);
    }
}
