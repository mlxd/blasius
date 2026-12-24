// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_pin_static.cpp
 * @brief Static self-registration of pin archives (ADR 0003 and 0005): a pin object
 *        linked into the program puts one descriptor in a linker section, and libblasius walks the
 *        section at the first lookup that needs a slot: no configuration, no `dlopen`, no constructor.
 *
 * Three programs link different pin objects (src/mgr/CMakeLists.txt), each its own ctest set:
 *
 * - `[good]`: one object that matches this build;
 * - `[mixed]`: a matching object linked after two that report a wrong table hash and a wrong version;
 * - `[twin]`: two matching objects, which share one copy of the per-slot code.
 *
 * The programs are linked with `-Wl,--wrap=dlopen`, so that every `dlopen` call is counted (it
 * works under the sanitizers, which intercept `dlopen` themselves, and needs no preload). The pool
 * is emptied with detail::setAdapterPinLimit(0), the K=0 build, whatever K this build has. The cases
 * use the process-wide table, so ctest runs each in its own process.
 */
// The tests spell their 64-bit indices `long long`.
#define BLASIUS_INT64 long long
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <dlfcn.h>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "blasius/blasius.h"
#include "blasius/blasius_config.h"
#include "dispatch_table.hpp"
#include "lapacke_route.hpp"

using namespace blasius;
namespace cfg = blasius::config;

#ifndef FORTRAN_PROVIDER_A
#error "FORTRAN_PROVIDER_A/B must name the fixture libraries"
#endif

/** @brief Every path passed to dlopen in this process, in call order (set by __wrap_dlopen). */
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the wrapper below has no other way to record
static std::vector<std::string>* g_dlopened = nullptr;

extern "C" {
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming): `--wrap` fixes these names
void* __real_dlopen(const char* path, int flags);
/** @brief Count the call, then make it. */
void* __wrap_dlopen(const char* path, int flags) {
    static std::vector<std::string> calls;
    g_dlopened = &calls;
    calls.emplace_back(path != nullptr ? path : "(null)");
    return __real_dlopen(path, flags);
}
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
}

namespace {

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr int kColMajor = 102;

/** @brief A fixture under the `fxf_` Symbol mangling. */
cfg::ProviderConfig fortranFx(const char* lib, cfg::IndexWidth width) {
    return {.lib_path = lib, .prefix = "fxf_", .suffix = width == cfg::IndexWidth::ILP64 ? "64_" : "", .index_width = width};
}

/** @brief Captures what BLASius logs (std::cerr) while alive. */
class LogCapture {
  public:
    LogCapture() : old_(std::cerr.rdbuf(out_.rdbuf())) {}
    ~LogCapture() { std::cerr.rdbuf(old_); }
    LogCapture(const LogCapture&) = delete;
    LogCapture(LogCapture&&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;
    LogCapture& operator=(LogCapture&&) = delete;
    [[nodiscard]] std::string text() const { return out_.str(); }

  private:
    std::ostringstream out_;
    std::streambuf* old_;
};

/** @brief The `dlopen` calls made so far. */
std::size_t dlopenCalls() { return g_dlopened != nullptr ? g_dlopened->size() : 0; }

/**
 * @brief The `dlopen` calls since call number `since` that opened a pin library.
 *
 * The lookups themselves open providers (the Fortran fixture, the baseline for the Gaps), so the
 * count of all calls is not what a pin archive is judged by: no pin library path is ever opened.
 */
std::size_t pinLibrariesOpened(std::size_t since) {
    std::size_t n = 0;
    for (std::size_t i = since; g_dlopened != nullptr && i < g_dlopened->size(); ++i) {
        n += (*g_dlopened)[i].find("pin_library") != std::string::npos ? 1 : 0;
    }
    return n;
}

/** @brief b[0] of a 2x2 LAPACKE_dgesv through `fn`: 10 * the tag of the provider whose Fortran dgesv ran. */
double dgesvThrough(void* fn) {
    using dgesv32_t = int(int, int, int, double*, int, int*, double*, int);
    double a[4] = {1.0, 0.0, 0.0, 1.0};
    double b[2] = {1.0, 1.0};
    int ipiv[2] = {};
    const int info = reinterpret_cast<dgesv32_t*>(fn)(kColMajor, 2, 1, a, 2, ipiv, b, 2);
    return info == 0 ? b[0] : -1000.0 - info;
}

/** @brief The Warnings in `text` that are about pin libraries or archives. */
std::size_t pinWarnings(const std::string& text) {
    std::size_t n = 0;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (line.find("[warning]") != std::string::npos && line.find("pin archive") != std::string::npos) { ++n; }
    }
    return n;
}

/** @brief Pool emptied, provider A Active: the setup of every case. */
DispatchTable& emptyPoolWithProviderA() {
    if (!detail::adapterBuilt()) { SKIP("this build has no Adapter (no pinned entries)"); }
    detail::setAdapterPinLimit(0);
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    return table;
}

} // namespace

TEST_CASE("A static pin archive adds a slot with no dlopen", "[good]") {
    auto& table = emptyPoolWithProviderA();
    const auto opened = dlopenCalls();
    LogCapture log;

    // Nothing has walked the section yet: the pool is full, and no field names a library.
    CHECK(detail::adapterPinSlotsUsed(LP64) == 0);
    const auto a = table.lookup("LAPACKE_dgesv", LP64);
    REQUIRE(a.status == Status::Ok);
    CHECK(dgesvThrough(a.fn) == 10.0); // on provider A's Fortran dgesv, through the archive's entries
    CHECK(detail::adapterPinSlotsUsed(LP64) == 1);
    CHECK(table.lookup("LAPACKE_dgesv", LP64).fn == a.fn); // the same identity keeps its slot
    // The other provider is another identity, and takes the next slot only if there is room: there is not.
    CHECK(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_B, LP64), "LAPACKE_dgesv").status == Status::Unsupported);

    CHECK(pinLibrariesOpened(opened) == 0); // no config, no library to open: the pin is not dlopened
    INFO(log.text());
    CHECK(pinWarnings(log.text()) == 0);
}

TEST_CASE("A static pin archive serves both Surfaces and both widths", "[good]") {
    auto& table = emptyPoolWithProviderA();
    for (const auto width : {cfg::IndexWidth::LP64, cfg::IndexWidth::ILP64}) {
        const auto dgesv = table.lookupNamed(fortranFx(FORTRAN_PROVIDER_A, width), "LAPACKE_dgesv");
        REQUIRE(dgesv.status == Status::Ok);
        CHECK(detail::adapterPinSlotsUsed(width) == 1);
    }
}

TEST_CASE("A static pin archive takes the number after the compiled-in slots", "[good]") {
    auto& table = emptyPoolWithProviderA();
    // The cap counts compiled-in and registered slots together: with room for one registered slot
    // only, the archive gets it, and a second identity does not.
    detail::setAdapterPinCap(detail::adapterPinSlots() + 1);
    REQUIRE(table.lookup("LAPACKE_dgesv", LP64).status == Status::Ok);
    CHECK(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_B, LP64), "LAPACKE_dgesv").status == Status::Unsupported);
}

TEST_CASE("With no room under the cap a static pin archive is not registered", "[good]") {
    auto& table = emptyPoolWithProviderA();
    detail::setAdapterPinCap(detail::adapterPinSlots());
    CHECK(table.lookup("LAPACKE_dgesv", LP64).status == Status::Unsupported);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 0);
}

TEST_CASE("A mismatched static pin archive is skipped with one Warning and a matching one serves", "[mixed]") {
    auto& table = emptyPoolWithProviderA();
    LogCapture log;
    const auto opened = dlopenCalls();
    for (int i = 0; i < 3; ++i) {
        const auto l = table.lookup("LAPACKE_dgesv", LP64);
        REQUIRE(l.status == Status::Ok); // the matching archive, whatever its position
        CHECK(dgesvThrough(l.fn) == 10.0);
    }
    const auto text = log.text();
    INFO(text);
    // One Warning for each refused archive, and none repeated by the later lookups.
    CHECK(pinWarnings(text) == 2);
    CHECK(text.find(std::string(64, '0')) != std::string::npos);                   // the wrong hash
    CHECK(text.find(std::string("is ") + blasius_version()) != std::string::npos); // this build's version
    CHECK(text.find("0.0.0-not-this-build") != std::string::npos);                 // the wrong version
    CHECK(text.find(detail::adapterPinTableHash()) != std::string::npos);          // this build's hash
    CHECK(detail::adapterPinSlotsUsed(LP64) == 1);
    CHECK(pinLibrariesOpened(opened) == 0);
}

TEST_CASE("A static pin archive that does not match adds no slot", "[bad]") {
    auto& table = emptyPoolWithProviderA();
    LogCapture log;
    CHECK(table.lookup("LAPACKE_dgesv", LP64).status == Status::Unsupported);
    CHECK(table.lookup("LAPACKE_dgetrf", LP64).status == Status::Unsupported);
    INFO(log.text());
    CHECK(pinWarnings(log.text()) == 1);
    CHECK(detail::adapterPinSlotsUsed(LP64) == 0);
}

TEST_CASE("A second static pin archive is skipped: both share one copy of the code", "[twin]") {
    auto& table = emptyPoolWithProviderA();
    LogCapture log;
    REQUIRE(table.lookup("LAPACKE_dgesv", LP64).status == Status::Ok);
    CHECK(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_B, LP64), "LAPACKE_dgesv").status == Status::Unsupported);
    INFO(log.text());
    CHECK(pinWarnings(log.text()) == 1);
    CHECK(log.text().find("static pin archive #2") != std::string::npos); // private-refs: allow (a log message)
    CHECK(detail::adapterPinSlotsUsed(LP64) == 1);
}
