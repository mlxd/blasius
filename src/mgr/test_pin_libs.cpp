// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_pin_libs.cpp
 * @brief Runtime pin libraries (ADR 0005): the `adapter_pin_libs` field adds
 *        pinned Adapter entry slots after the compiled-in ones, opened only when a lookup needs
 *        a slot, and accepted only from the exact same build.
 *
 * The pin libraries are the in-tree ones (pin_library.cpp, built from the same per-slot source as
 * the compiled-in slots): `a` and `b` match this build, the `bad_hash` and `bad_version` ones
 * report a wrong hash of the generated tables or a wrong version. The pool is emptied with
 * detail::setAdapterPinLimit(0), the K=0 build, whatever K this build has.
 *
 * The cases use the process-wide table, so ctest runs each in its own process. Under
 * ThreadSanitizer: `ctest --preset tsan -L adapter_route -R "pin lib|slot"`.
 */
// The tests spell their 64-bit indices `long long`.
#define BLASIUS_INT64 long long
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <dlfcn.h>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "blasius/blasius.h"
#include "blasius/blasius_config.h"
#include "dispatch_table.hpp"
#include "lapacke_route.hpp"

using namespace blasius;
namespace cfg = blasius::config;

#ifndef PIN_LIBRARY_A
#error "PIN_LIBRARY_A/B/BAD_HASH/BAD_VERSION/NOT_A_PIN and FORTRAN_PROVIDER_A/B must name the fixture libraries"
#endif

namespace {

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;
constexpr int kColMajor = 102;

/** @brief A fixture under the `fxf_` Symbol mangling. */
cfg::ProviderConfig fortranFx(const char* lib, cfg::IndexWidth width) {
    return {.lib_path = lib, .prefix = "fxf_", .suffix = width == ILP64 ? "64_" : "", .index_width = width};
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

std::size_t count(const std::string& haystack, const std::string& needle) {
    std::size_t n = 0;
    for (auto pos = haystack.find(needle); pos != std::string::npos; pos = haystack.find(needle, pos + needle.size())) {
        ++n;
    }
    return n;
}

using ddot32_t = double(int, const double*, int, const double*, int);
using ddot64_t = double(long long, const double*, long long, const double*, long long);
using dgesv32_t = int(int, int, int, double*, int, int*, double*, int);
using dgesv64_t = long long(int, long long, long long, double*, long long, long long*, double*, long long);

/** @brief b[0] of a 2x2 LAPACKE_dgesv through `fn`: 10 * the tag of the provider whose Fortran dgesv ran. */
double dgesvThrough(void* fn, cfg::IndexWidth width) {
    double a[4] = {1.0, 0.0, 0.0, 1.0};
    double b[2] = {1.0, 1.0};
    long long info = -1;
    if (width == ILP64) {
        long long ipiv[2] = {};
        info = reinterpret_cast<dgesv64_t*>(fn)(kColMajor, 2, 1, a, 2, ipiv, b, 2);
    } else {
        int ipiv[2] = {};
        info = reinterpret_cast<dgesv32_t*>(fn)(kColMajor, 2, 1, a, 2, ipiv, b, 2);
    }
    return info == 0 ? b[0] : -1000.0 - static_cast<double>(info);
}

/** @brief Set `adapter_pin_libs` through the C API, as an application would. */
void setPinLibs(const std::vector<std::string>& paths) {
    std::vector<const char*> c;
    c.reserve(paths.size());
    for (const auto& p : paths) {
        c.push_back(p.c_str());
    }
    REQUIRE(blasius_set_adapter_pin_libs(c.data(), c.size()) == BLASIUS_STATUS_OK);
}

/** @brief Whether the process has `path` mapped (dlopen would not load it). */
bool isMapped(const std::string& path) {
    void* h = dlopen(path.c_str(), RTLD_LAZY | RTLD_NOLOAD);
    if (h != nullptr) { dlclose(h); }
    return h != nullptr;
}

int usedSlots(cfg::IndexWidth width) { return detail::adapterPinSlotsUsed(width); }

/** @brief The Warnings in `text` that are about pin libraries (the fixtures' own "serves no CBLAS" ones are not). */
std::size_t pinLibWarnings(const std::string& text) {
    std::size_t n = 0;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (line.find("[warning]") != std::string::npos &&
            (line.find("pin library") != std::string::npos || line.find("adapter_pin_libs") != std::string::npos)) {
            ++n;
        }
    }
    return n;
}

/** @brief Skip a build with no Adapter. */
#define REQUIRE_ADAPTER()                                                                       \
    do {                                                                                        \
        if (!detail::adapterBuilt()) { SKIP("this build has no Adapter (no pinned entries)"); } \
    } while (false)

} // namespace

TEST_CASE("With K=0 or a full pool, a pin library adds a slot the next Adapter lookup uses", "[pin_libs]") {
    REQUIRE_ADAPTER();
    detail::setAdapterPinLimit(0); // the compiled-in slots are all taken (or there are none)
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    LogCapture log;

    // Without the field: a full pool.
    CHECK(table.lookup("LAPACKE_dgesv", LP64).status == Status::Unsupported);

    setPinLibs({PIN_LIBRARY_A});
    const auto a = table.lookup("LAPACKE_dgesv", LP64);
    REQUIRE(a.status == Status::Ok);
    REQUIRE(a.fn != nullptr);
    CHECK(dgesvThrough(a.fn, LP64) == 10.0); // on the right Fortran-only fake
    CHECK(usedSlots(LP64) == 1);
    CHECK(isMapped(PIN_LIBRARY_A));
    // The same identity keeps the slot and the pointer; ILP64 takes the library's other half.
    CHECK(table.lookup("LAPACKE_dgesv", LP64).fn == a.fn);
    const auto a64 = table.lookupNamed(fortranFx(FORTRAN_PROVIDER_A, ILP64), "LAPACKE_dgesv");
    REQUIRE(a64.status == Status::Ok);
    CHECK(dgesvThrough(a64.fn, ILP64) == 10.0);
    // Another routine of the same slot, from the same library.
    CHECK(table.lookupNamed(fortranFx(FORTRAN_PROVIDER_A, LP64), "LAPACKE_dgetrf").status == Status::Ok);
    // Only the pool's own full-pool Warning came from the first lookup; the library raised none.
    CHECK(pinLibWarnings(log.text()) == 0);
}

TEST_CASE("A pin library is opened only when a lookup needs a slot", "[pin_libs]") {
    REQUIRE_ADAPTER();
    detail::setAdapterPinLimit(0);
    auto& table = DispatchTable::instance();
    setPinLibs({PIN_LIBRARY_A, PIN_LIBRARY_B});
    CHECK_FALSE(isMapped(PIN_LIBRARY_A)); // setting the field opens nothing
    CHECK_FALSE(isMapped(PIN_LIBRARY_B));
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    CHECK_FALSE(isMapped(PIN_LIBRARY_A)); // nor does a Swap

    REQUIRE(table.lookup("LAPACKE_dgesv", LP64).status == Status::Ok);
    CHECK(isMapped(PIN_LIBRARY_A));       // the first slot needed: the first library
    CHECK_FALSE(isMapped(PIN_LIBRARY_B)); // and not the second, until another slot is needed

    const auto b = table.lookupNamed(fortranFx(FORTRAN_PROVIDER_B, LP64), "LAPACKE_dgesv");
    REQUIRE(b.status == Status::Ok);
    CHECK(isMapped(PIN_LIBRARY_B));
    CHECK(dgesvThrough(b.fn, LP64) == 20.0);
    CHECK(usedSlots(LP64) == 2);
}

TEST_CASE("A pin library's slot holds the entries of both Surfaces", "[pin_libs][cblas]") {
    REQUIRE_ADAPTER();
    detail::setAdapterPinLimit(0);
    auto& table = DispatchTable::instance();
    setPinLibs({PIN_LIBRARY_A});
    for (const auto width : {LP64, ILP64}) {
        const auto ddot = table.lookupNamed(fortranFx(FORTRAN_PROVIDER_BLAS_A, width), "cblas_ddot");
        REQUIRE(ddot.status == Status::Ok);
        const double x[3] = {1.0, 1.0, 1.0};
        const double dot =
            width == ILP64 ? reinterpret_cast<ddot64_t*>(ddot.fn)(3, x, 1, x, 1) : reinterpret_cast<ddot32_t*>(ddot.fn)(3, x, 1, x, 1);
        CHECK(dot == 3.0 + 11000.0); // the fixture's Fortran ddot ran: sum + 1000 * tag
        const auto dgesv = table.lookupNamed(fortranFx(FORTRAN_PROVIDER_BLAS_A, width), "LAPACKE_dgesv");
        REQUIRE(dgesv.status == Status::Ok);
        CHECK(dgesvThrough(dgesv.fn, width) == 110.0);
        CHECK(usedSlots(width) == 1); // one slot for both Surfaces
    }
}

TEST_CASE("A free compiled-in slot is used before any pin library is opened", "[pin_libs]") {
    REQUIRE_ADAPTER();
    if (detail::adapterPinSlots() == 0) { SKIP("this build has BLASIUS_ADAPTER_PIN_SLOTS=0"); }
    setPinLibs({PIN_LIBRARY_A});
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    REQUIRE(table.lookup("LAPACKE_dgesv", LP64).status == Status::Ok);
    CHECK_FALSE(isMapped(PIN_LIBRARY_A));
}

namespace {

/** @brief Pool emptied, provider A Active: the setup of the skip cases. */
DispatchTable& emptyPoolWithProviderA() {
    detail::setAdapterPinLimit(0);
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    return table;
}

} // namespace

TEST_CASE("A library with the wrong table hash is skipped with one Warning naming both hashes", "[pin_libs][exact_build]") {
    REQUIRE_ADAPTER();
    auto& table = emptyPoolWithProviderA();
    const std::string hash = detail::adapterPinTableHash();
    REQUIRE(hash.size() == 64);
    setPinLibs({PIN_LIBRARY_BAD_HASH});
    LogCapture log;
    for (int i = 0; i < 3; ++i) {
        const auto l = table.lookup("LAPACKE_dgesv", LP64);
        CHECK(l.status == Status::Unsupported); // as for a full pool
        CHECK(l.fn == nullptr);
    }
    const auto text = log.text();
    INFO(text);
    CHECK(pinLibWarnings(text) == 1);
    CHECK(text.find(PIN_LIBRARY_BAD_HASH) != std::string::npos);
    CHECK(text.find(std::string(64, '0')) != std::string::npos); // its hash
    CHECK(text.find(hash) != std::string::npos);                 // and this build's
    CHECK(usedSlots(LP64) == 0);
}

TEST_CASE("A library with the wrong version is skipped with one Warning naming both versions", "[pin_libs][exact_build]") {
    REQUIRE_ADAPTER();
    auto& table = emptyPoolWithProviderA();
    setPinLibs({PIN_LIBRARY_BAD_VERSION});
    LogCapture log;
    CHECK(table.lookup("LAPACKE_dgesv", LP64).status == Status::Unsupported);
    CHECK(table.lookup("LAPACKE_dgetrf", LP64).status == Status::Unsupported);
    const auto text = log.text();
    INFO(text);
    CHECK(pinLibWarnings(text) == 1);
    CHECK(text.find("0.0.0-not-this-build") != std::string::npos);
    CHECK(text.find(std::string("is ") + blasius_version()) != std::string::npos);
}

TEST_CASE("A refused library does not stop the next one", "[pin_libs][exact_build]") {
    REQUIRE_ADAPTER();
    auto& table = emptyPoolWithProviderA();
    setPinLibs({PIN_LIBRARY_BAD_HASH, PIN_LIBRARY_A});
    LogCapture log;
    const auto l = table.lookup("LAPACKE_dgesv", LP64);
    REQUIRE(l.status == Status::Ok);
    CHECK(dgesvThrough(l.fn, LP64) == 10.0);
    CHECK(pinLibWarnings(log.text()) == 1);
}

TEST_CASE("A path that cannot be opened is skipped with one Warning", "[pin_libs]") {
    REQUIRE_ADAPTER();
    auto& table = emptyPoolWithProviderA();
    setPinLibs({"/nonexistent/libblasius_pins.so"});
    LogCapture log;
    CHECK(table.lookup("LAPACKE_dgesv", LP64).status == Status::Unsupported);
    CHECK(table.lookup("LAPACKE_dgesv", LP64).status == Status::Unsupported);
    INFO(log.text());
    CHECK(pinLibWarnings(log.text()) == 1);
    CHECK(log.text().find("/nonexistent/libblasius_pins.so") != std::string::npos);
    CHECK(log.text().find("could not be opened") != std::string::npos);
}

TEST_CASE("A library without the pin symbol is skipped with one Warning, and the next one serves", "[pin_libs]") {
    REQUIRE_ADAPTER();
    auto& table = emptyPoolWithProviderA();
    setPinLibs({PIN_LIBRARY_NOT_A_PIN, PIN_LIBRARY_A});
    LogCapture log;
    const auto l = table.lookup("LAPACKE_dgesv", LP64);
    REQUIRE(l.status == Status::Ok);
    CHECK(pinLibWarnings(log.text()) == 1);
    CHECK(log.text().find("not a pin library") != std::string::npos);
}

TEST_CASE("The cap counts compiled-in and registered slots together", "[pin_libs][cap]") {
    REQUIRE_ADAPTER();
    detail::setAdapterPinLimit(0);
    // The real cap is 64; a lower one reaches it with the two libraries there are.
    CHECK(detail::adapterPinSlotCapacity() == 64);
    const auto k = detail::adapterPinSlots();
    detail::setAdapterPinCap(k + 1);
    auto& table = DispatchTable::instance();
    setPinLibs({PIN_LIBRARY_A, PIN_LIBRARY_B});
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    LogCapture log;
    REQUIRE(table.lookup("LAPACKE_dgesv", LP64).status == Status::Ok); // slot K, the last the cap allows
    const auto b = table.lookupNamed(fortranFx(FORTRAN_PROVIDER_B, LP64), "LAPACKE_dgesv");
    CHECK(b.status == Status::Unsupported);
    CHECK_FALSE(isMapped(PIN_LIBRARY_B)); // past the cap: not even opened
    INFO(log.text());
    CHECK(pinLibWarnings(log.text()) == 0);
    CHECK(count(log.text(), "pinned Adapter entry slots") == 1); // the pool's usual one Warning
}

TEST_CASE("In a static build the field is ignored with one Warning", "[pin_libs][static]") {
    REQUIRE_ADAPTER();
    detail::setAdapterPinLimit(0);
    detail::setAdapterPinLibsIgnored(true); // what BLASIUS_STATIC compiles in
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    setPinLibs({PIN_LIBRARY_A});
    LogCapture log;
    for (int i = 0; i < 3; ++i) {
        CHECK(table.lookup("LAPACKE_dgesv", LP64).status == Status::Unsupported);
    }
    CHECK_FALSE(isMapped(PIN_LIBRARY_A));
    INFO(log.text());
    CHECK(pinLibWarnings(log.text()) == 1);
    CHECK(log.text().find("static libblasius") != std::string::npos);
}

TEST_CASE("Concurrent lookups that trigger a load add each slot once", "[pin_libs][race]") {
    REQUIRE_ADAPTER();
    detail::setAdapterPinLimit(0);
    auto& table = DispatchTable::instance();
    setPinLibs({PIN_LIBRARY_A, PIN_LIBRARY_B});
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());

    std::atomic<int> bad{0};
    std::atomic<bool> go{false};
    std::vector<std::thread> threads;
    threads.reserve(8);
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&, i] {
            while (!go.load()) {
                std::this_thread::yield();
            }
            const auto width = i % 2 == 0 ? LP64 : ILP64;
            const bool is_a = (i / 2) % 2 == 0;
            for (int n = 0; n < 40; ++n) {
                const auto l = table.lookupNamed(fortranFx(is_a ? FORTRAN_PROVIDER_A : FORTRAN_PROVIDER_B, width), "LAPACKE_dgesv");
                if (l.status != Status::Ok || dgesvThrough(l.fn, width) != (is_a ? 10.0 : 20.0)) { bad.fetch_add(1); }
            }
        });
    }
    go = true;
    for (auto& t : threads) {
        t.join();
    }
    CHECK(bad.load() == 0);
    CHECK(usedSlots(LP64) == 2);
    CHECK(usedSlots(ILP64) == 2);
}

TEST_CASE("The environment sets the field", "[pin_libs][env]") {
    REQUIRE_ADAPTER();
    detail::setAdapterPinLimit(0);
    // Read at the first configuration read of the process, which no case has made yet.
    // NOLINTNEXTLINE(concurrency-mt-unsafe): set before any thread of this single-case process exists
    REQUIRE(setenv("BLASIUS_ADAPTER_PIN_LIBS", PIN_LIBRARY_A, 1) == 0);
    auto& table = DispatchTable::instance();
    REQUIRE(table.swap(fortranFx(FORTRAN_PROVIDER_A, LP64)).has_value());
    const auto l = table.lookup("LAPACKE_dgesv", LP64);
    REQUIRE(l.status == Status::Ok);
    CHECK(dgesvThrough(l.fn, LP64) == 10.0);
    CHECK(isMapped(PIN_LIBRARY_A));
}
