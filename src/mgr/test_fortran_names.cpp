// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_fortran_names.cpp
 * @brief The Fortran entry points: arguments and results through the stubs, a Swap moving the C and
 *        the Fortran names together, Gaps, and the routines with a rule of their own.
 *
 * test_fortran_lengths.cpp calls every one of them.
 *
 * Two copies of one fixture stand in for the providers (test_fortran_names_provider.c). The
 * process-wide table keeps filled entries, so ctest runs every case in its own process. Labelled
 * `swap` too, for the tsan preset.
 */
// The tests spell their 64-bit indices `long long`.
#define BLASIUS_INT64 long long
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <catch2/catch_test_macros.hpp>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "blasius/blasius.h"
#include "blasius/blasius_lapack_info.h"
#include "blasius_test_nocore.h"
#include "compiler.hpp"
#include "configuration.hpp"
#include "dispatch_table.hpp"
#include "fortran_complex.h"
#include "unserved_stubs.hpp"

using namespace blasius;
namespace cfg = blasius::config;

#ifndef FORTRAN_PROVIDER_1
#error "FORTRAN_PROVIDER_1 / FORTRAN_PROVIDER_2 must name the fixture libraries"
#endif

// What a Fortran compiler would generate a call to. No BLASius header declares these. Those with a
// COMPLEX result are called from C (src/compat/test_fortran_complex.c), and here only their C++ half.
extern "C" {
double blasius_ddot_(const std::int32_t*, const double*, const std::int32_t*, const double*, const std::int32_t*);
double blasius_ddot_64_(const std::int64_t*, const double*, const std::int64_t*, const double*, const std::int64_t*);
float blasius_sdot_(const std::int32_t*, const float*, const std::int32_t*, const float*, const std::int32_t*);
double blasius_dasum_(const std::int32_t*, const double*, const std::int32_t*);
double blasius_dasum_64_(const std::int64_t*, const double*, const std::int64_t*);
double blasius_dnrm2_(const std::int32_t*, const double*, const std::int32_t*);
void blasius_dscal_(const std::int32_t*, const double*, double*, const std::int32_t*);
void blasius_dgemmtr_(const char*, const char*, const char*, const std::int32_t*, const std::int32_t*, const double*, const double*,
                      const std::int32_t*, const double*, const std::int32_t*, const double*, double*, const std::int32_t*);
void blasius_dgemmtr_64_(const char*, const char*, const char*, const std::int64_t*, const std::int64_t*, const double*, const double*,
                         const std::int64_t*, const double*, const std::int64_t*, const double*, double*, const std::int64_t*);
void blasius_sgemmtr_(const char*, const char*, const char*, const std::int32_t*, const std::int32_t*, const float*, const float*,
                      const std::int32_t*, const float*, const std::int32_t*, const float*, float*, const std::int32_t*);
void blasius_chla_transtype_(char*, std::size_t, const std::int32_t*);
void blasius_chla_transtype_64_(char*, std::size_t, const std::int64_t*);
double blasius_dlamch_(const char*, std::size_t);
void blasius_dgetrf_(const std::int32_t*, const std::int32_t*, double*, const std::int32_t*, std::int32_t*, std::int32_t*);
void blasius_dgetrf_64_(const std::int64_t*, const std::int64_t*, double*, const std::int64_t*, std::int64_t*, std::int64_t*);
std::int32_t blasius_ilaenv_(const std::int32_t*, const char*, const char*, const std::int32_t*, const std::int32_t*, const std::int32_t*,
                             const std::int32_t*, std::size_t, std::size_t);
std::int64_t blasius_ilaenv_64_(const std::int64_t*, const char*, const char*, const std::int64_t*, const std::int64_t*,
                                const std::int64_t*, const std::int64_t*, std::size_t, std::size_t);
// A procedure argument between two others.
void blasius_dgees_(const char*, const char*, std::int32_t (*)(const double*, const double*), const std::int32_t*, double*,
                    const std::int32_t*, std::int32_t*, double*, double*, double*, const std::int32_t*, double*, const std::int32_t*,
                    std::int32_t*, std::int32_t*, std::size_t, std::size_t);
void blasius_dgees_64_(const char*, const char*, std::int64_t (*)(const double*, const double*), const std::int64_t*, double*,
                       const std::int64_t*, std::int64_t*, double*, double*, double*, const std::int64_t*, double*, const std::int64_t*,
                       std::int64_t*, std::int64_t*, std::size_t, std::size_t);
// Nothing serves the next seven. INFO is the 3rd argument of dlasq2, the 9th of dgetrs, whose first
// is a CHARACTER, and the 35th of zgedmdq, whose first six are. In xerbla it is an input.
void blasius_dlasq2_(const std::int32_t*, double*, std::int32_t*);
void blasius_dlasq2_64_(const std::int64_t*, double*, std::int64_t*);
void blasius_dgetrs_(const char*, const std::int32_t*, const std::int32_t*, const double*, const std::int32_t*, const std::int32_t*,
                     double*, const std::int32_t*, std::int32_t*, std::size_t);
void blasius_dgetrs_64_(const char*, const std::int64_t*, const std::int64_t*, const double*, const std::int64_t*, const std::int64_t*,
                        double*, const std::int64_t*, std::int64_t*, std::size_t);
void blasius_zgedmdq_();
void blasius_zgedmdq_64_();
void blasius_xerbla_(const char*, const std::int32_t*, std::size_t);
// 35 addresses and 6 hidden CHARACTER lengths, most of them on the stack.
void blasius_cgedmdq_();
void blasius_cgedmdq_64_();
}

namespace {

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;

cfg::ProviderConfig fixture(int tag, cfg::IndexWidth width) {
    return {
        .lib_path = tag == 1 ? FORTRAN_PROVIDER_1 : FORTRAN_PROVIDER_2,
        .prefix = "fxn_",
        .suffix = width == ILP64 ? "64_" : "",
        .index_width = width,
    };
}
std::vector<cfg::ProviderConfig> fixture2AsBaseline(cfg::IndexWidth width) { return {fixture(2, width)}; }
std::vector<cfg::ProviderConfig> noBaseline(cfg::IndexWidth /*unused*/) { return {}; }

/** @brief An Application override of `fortran.unserved`, as blasius_set_fortran_unserved() makes it. */
void setUnserved(cfg::fortran_unserved mode) {
    REQUIRE(Configuration::instance().fortranUnserved(cfg::tier::application, mode).code == status::ok);
}

/** @brief The process-wide table, empty, with a chosen baseline, `on_missing=baseline` and `fortran.unserved=info`. */
DispatchTable& freshTable(BaselineSource baseline = &noBaseline) {
    auto& table = DispatchTable::instance();
    table.reset();
    table.setBaselineSource(baseline);
    table.setOnMissing(OnMissing::Baseline);
    setUnserved(cfg::fortran_unserved::info);
    return table;
}

const double kOnes[3] = {1.0, 1.0, 1.0};
constexpr std::int32_t k1 = 1;
constexpr std::int32_t k3 = 3;
constexpr std::int64_t k1l = 1;
constexpr std::int64_t k3l = 3;

/** @brief The fixture that served a ddot, by the C name. */
double cTag(cfg::IndexWidth width) {
    return (width == ILP64 ? cblas_ddot_64(3, kOnes, 1, kOnes, 1) : cblas_ddot(3, kOnes, 1, kOnes, 1)) / 3.0;
}
/** @brief The fixture that served a ddot, by the Fortran name. */
double fortranTag(cfg::IndexWidth width) {
    return (width == ILP64 ? blasius_ddot_64_(&k3l, kOnes, &k1l, kOnes, &k1l) : blasius_ddot_(&k3, kOnes, &k1, kOnes, &k1)) / 3.0;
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

std::size_t count(const std::string& haystack, const std::string& needle) {
    std::size_t n = 0;
    for (auto pos = haystack.find(needle); pos != std::string::npos; pos = haystack.find(needle, pos + needle.size())) {
        ++n;
    }
    return n;
}

struct DeathResult {
    bool aborted{false};
    std::string output; /**< the child's stderr */
};

/** @brief Runs `body` in a forked child that is expected to abort, with core dumps off. */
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

/** @brief Whether a caller passes the hidden CHARACTER lengths, as Fortran does, or leaves them out, as most C callers do. */
enum class Lengths : bool { Left_out, Passed };

/** @brief Calls `entry` with 35 addresses and, if asked, six hidden lengths, none of which is 1. */
template <std::size_t... I>
BLASIUS_NO_SANITIZE_FUNCTION void callWith(void (*entry)(), const std::array<double*, 35>& v, Lengths lengths,
                                           std::index_sequence<I...> /*arguments*/) {
    using Address = double*;
    if (lengths == Lengths::Passed) {
        using Sig = void(std::tuple_element_t<I, std::array<Address, 35>>..., std::size_t, std::size_t, std::size_t, std::size_t,
                         std::size_t, std::size_t);
        reinterpret_cast<Sig*>(entry)(v[I]..., 101, 102, 103, 104, 105, 106);
    } else {
        using Sig = void(std::tuple_element_t<I, std::array<Address, 35>>...);
        reinterpret_cast<Sig*>(entry)(v[I]...);
    }
}

/** @brief Calls the fixture's CGEDMDQ and returns what it stored, less the arguments' share: its tag, if each length was 1. */
double callWide(void (*entry)(), Lengths lengths) {
    std::array<double, 35> v{};
    double expected = 0.0;
    for (std::size_t i = 0; i < v.size(); ++i) {
        v[i] = static_cast<double>((7 * i) + 3);
        expected += v[i] * static_cast<double>(i + 1);
    }
    expected += 1 + 2 + 3 + 4 + 5 + 6; // six lengths of 1, whatever the caller passed
    std::array<double*, 35> arguments{};
    std::ranges::transform(v, arguments.begin(), [](double& x) { return &x; });
    callWith(entry, arguments, lengths, std::make_index_sequence<35>{});
    return v[0] - expected;
}

/**
 * @brief Calls `entry`, whose argument `info` is INFO, and checks that it stored the reserved value
 *        there, as an integer of `width`, and changed no other byte of its 35 arguments.
 */
void checkReports(void (*entry)(), std::size_t info, cfg::IndexWidth width) {
    using Cell = std::array<unsigned char, 16>; // wider than INFO, to see a write past it
    alignas(16) std::array<Cell, 35> cells{};
    for (auto& cell : cells) {
        cell.fill(0xa5);
    }
    auto want = cells;
    if (width == ILP64) {
        const std::int64_t value = BLASIUS_LAPACK_INFO_UNSERVED;
        std::memcpy(want[info - 1].data(), &value, sizeof value);
    } else {
        const std::int32_t value = BLASIUS_LAPACK_INFO_UNSERVED;
        std::memcpy(want[info - 1].data(), &value, sizeof value);
    }
    std::array<double*, 35> arguments{};
    std::ranges::transform(cells, arguments.begin(), [](Cell& c) { return reinterpret_cast<double*>(c.data()); });
    callWith(entry, arguments, Lengths::Passed, std::make_index_sequence<35>{});
    REQUIRE(cells == want);
}

} // namespace

TEST_CASE("The Fortran table has the 155 BLAS and 1934 LAPACK routines", "[fortran_names]") {
    STATIC_REQUIRE(detail::kFortranRoutineCount == 155 + 1934);
    STATIC_REQUIRE(detail::routineName(detail::FortranRoutine::dgemm) == std::string_view{"dgemm"});
    STATIC_REQUIRE(detail::routineName(detail::FortranRoutine::dgetrf) == std::string_view{"dgetrf"});
}

TEST_CASE("Every argument and hidden length arrives, first call and later ones", "[fortran_names]") {
    for (const auto lengths : {Lengths::Passed, Lengths::Left_out}) {
        auto& table = freshTable();
        REQUIRE(table.swap(fixture(1, LP64)).has_value());
        REQUIRE(table.swap(fixture(2, ILP64)).has_value());
        for (int call = 0; call < 3; ++call) { // the first one resolves the routine
            REQUIRE(callWide(&blasius_cgedmdq_, lengths) == 1e6);
            REQUIRE(callWide(&blasius_cgedmdq_64_, lengths) == 2e6);
        }
    }
}

TEST_CASE("The lengths of text arguments arrive as the caller passed them", "[fortran_names]") {
    auto& table = freshTable();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.swap(fixture(2, ILP64)).has_value());
    const std::array<std::int32_t, 5> n{1, 11, 12, 13, 14};
    REQUIRE(blasius_ilaenv_(n.data(), "DGETRF", "UN", &n[1], &n[2], &n[3], &n[4], 6, 2) == 10602);
    REQUIRE(blasius_ilaenv_(n.data(), "DGETRF", "UN", &n[1], &n[2], &n[3], &n[4], 1, 0) == 10100);
    const std::array<std::int64_t, 5> n64{1, 11, 12, 13, 14};
    REQUIRE(blasius_ilaenv_64_(n64.data(), "DGETRF", "UN", &n64[1], &n64[2], &n64[3], &n64[4], 6, 2) == 20602);
}

TEST_CASE("Results of every kind come back", "[fortran_names]") {
    auto& table = freshTable();
    REQUIRE(table.swap(fixture(2, LP64)).has_value());
    REQUIRE(table.swap(fixture(1, ILP64)).has_value());
    REQUIRE(blasius_ddot_(&k3, kOnes, &k1, kOnes, &k1) == 6.0);
    const float x = 1.5F;
    REQUIRE(blasius_sdot_(&k3, &x, &k1, &x, &k1) == 13.5F);
}

TEST_CASE("?ladiv stores its COMPLEX result whatever the provider's return convention", "[fortran_names]") {
    // The provider's own zladiv aborts: how it returns its result depends on the compiler.
    auto& table = freshTable();
    for (const auto returns : {cfg::FortranReturns::Gnu, cfg::FortranReturns::Intel, cfg::FortranReturns::F2c}) {
        auto lp64 = fixture(1, LP64);
        lp64.fortran_returns = returns;
        auto ilp64 = fixture(2, ILP64);
        ilp64.fortran_returns = returns;
        REQUIRE(table.swap(lp64).has_value());
        REQUIRE(table.swap(ilp64).has_value());
        const std::array x{10.0, 20.0};
        const std::array y{30.0, 40.0};
        std::array z{0.0, 0.0};
        blasius_detail_zladiv_(x.data(), y.data(), z.data());
        REQUIRE(z == std::array{11.0, 90.0});
        blasius_detail_zladiv_64_(x.data(), y.data(), z.data());
        REQUIRE(z == std::array{12.0, 90.0});
        const std::array u{1.0F, 2.0F};
        const std::array v{3.0F, 4.0F};
        std::array c{0.0F, 0.0F};
        blasius_detail_cladiv_(u.data(), v.data(), c.data());
        REQUIRE(c == std::array{2.0F, 9.0F});
        blasius_detail_cladiv_64_(u.data(), v.data(), c.data());
        REQUIRE(c == std::array{3.0F, 9.0F});
    }
}

TEST_CASE("A CHARACTER result, a CHARACTER argument and a procedure argument pass through", "[fortran_names]") {
    auto& table = freshTable();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.swap(fixture(2, ILP64)).has_value());
    char text = ' ';
    const std::int32_t trans = 111;
    blasius_chla_transtype_(&text, 1, &trans);
    REQUIRE(text == '1');
    const std::int64_t trans64 = 111;
    blasius_chla_transtype_64_(&text, 1, &trans64);
    REQUIRE(text == '2');
    REQUIRE(blasius_dlamch_("E", 1) == 'E');

    std::int32_t selected = 0;
    std::int32_t info = -99;
    blasius_dgees_(
        "V", "S", [](const double* re, const double* im) { return static_cast<std::int32_t>((*re * 10) + *im); }, &k1, nullptr, &k1,
        &selected, nullptr, nullptr, nullptr, &k1, nullptr, &k1, nullptr, &info, 1, 1);
    REQUIRE((selected == 12 && info == 0));
    std::int64_t selected64 = 0;
    std::int64_t info64 = -99;
    blasius_dgees_64_(
        "V", "S", [](const double* re, const double* im) { return static_cast<std::int64_t>((*re * 10) + *im); }, &k1l, nullptr, &k1l,
        &selected64, nullptr, nullptr, nullptr, &k1l, nullptr, &k1l, nullptr, &info64, 1, 1);
    REQUIRE((selected64 == 22 && info64 == 0));
}

TEST_CASE("A Swap moves the C and the Fortran names together", "[fortran_names][swap]") {
    auto& table = freshTable();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.swap(fixture(1, ILP64)).has_value());
    for (const int tag : {2, 1, 2}) {
        REQUIRE(table.swap(fixture(tag, LP64)).has_value());
        REQUIRE(cTag(LP64) == tag);
        REQUIRE(fortranTag(LP64) == tag);
        // The other width's Slot is its own.
        REQUIRE(cTag(ILP64) == 1);
        REQUIRE(fortranTag(ILP64) == 1);
    }
    REQUIRE(table.swap(fixture(2, ILP64)).has_value());
    REQUIRE(cTag(ILP64) == 2);
    REQUIRE(fortranTag(ILP64) == 2);
}

TEST_CASE("A Swap back finds a provider's Fortran routines without another lookup", "[fortran_names][swap]") {
    auto& table = freshTable();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(fortranTag(LP64) == 1);
    REQUIRE(table.swap(fixture(2, LP64)).has_value());
    REQUIRE(fortranTag(LP64) == 2);
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    const auto lookups = detail::symbolLookupCount();
    REQUIRE(fortranTag(LP64) == 1);
    REQUIRE(detail::symbolLookupCount() == lookups);
}

TEST_CASE("?gemmtr is served by the provider's ?gemmt when it has one", "[fortran_names]") {
    auto& table = freshTable();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.swap(fixture(2, ILP64)).has_value());
    double c = 0.0;
    blasius_dgemmtr_("U", "N", "N", &k1, &k1, kOnes, kOnes, &k1, kOnes, &k1, kOnes, &c, &k1);
    REQUIRE(c == 1.0);
    blasius_dgemmtr_64_("U", "N", "N", &k1l, &k1l, kOnes, kOnes, &k1l, kOnes, &k1l, kOnes, &c, &k1l);
    REQUIRE(c == 2.0);
    const float one = 1.0F;
    float single = 0.0F;
    blasius_sgemmtr_("U", "N", "N", &k1, &k1, &one, &one, &k1, &one, &k1, &one, &single,
                     &k1); // no sgemmt in this provider: its own sgemmtr
    REQUIRE(single == -1.0F);
}

TEST_CASE("A Fortran Gap is served by the Baseline provider and logged once", "[fortran_names][gap]") {
    auto& table = freshTable(&fixture2AsBaseline);
    REQUIRE(table.setNumThreads(3).has_value());
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.swap(fixture(1, ILP64)).has_value());
    const LogCapture log;
    for (int call = 0; call < 3; ++call) {
        REQUIRE(blasius_dasum_(&k3, kOnes, &k1) == 300.0);
        REQUIRE(blasius_dasum_64_(&k3l, kOnes, &k1l) == 300.0);
    }
    REQUIRE(count(log.str(),
                  "Fortran routine 'dasum' (lp64) is not provided by the active provider '" FORTRAN_PROVIDER_1
                  "'; served by the baseline provider '" FORTRAN_PROVIDER_2 "'") == 1);
    REQUIRE(count(log.str(), "Fortran routine 'dasum' (ilp64)") == 1);
    REQUIRE(fortranTag(LP64) == 1); // the provider's own routines stay with it

    std::int32_t info = 0; // a LAPACK Gap like a BLAS one
    blasius_dgetrf_(&k1, &k1, nullptr, &k1, nullptr, &info);
    REQUIRE(info == 7);
    std::int64_t info64 = 0;
    blasius_dgetrf_64_(&k1l, &k1l, nullptr, &k1l, nullptr, &info64);
    REQUIRE(info64 == 7);
    REQUIRE(count(log.str(), "Fortran routine 'dgetrf' (lp64)") == 1);

    double x = 0.0;
    const double alpha = 1.0;
    blasius_dscal_(&k1, &alpha, &x, &k1);
    REQUIRE(x == 3.0); // the requested thread count reached the baseline before its first call
}

TEST_CASE("A REAL function of an f2c provider is a Gap", "[fortran_names][gap]") {
    // It returns a double, which the caller would read as a float.
    auto& table = freshTable(&fixture2AsBaseline);
    auto f2c = fixture(1, LP64);
    f2c.fortran_returns = cfg::FortranReturns::F2c;
    REQUIRE(table.swap(f2c).has_value());
    const LogCapture log;
    const float x = 1.0F;
    REQUIRE(blasius_sdot_(&k3, &x, &k1, &x, &k1) == 6.0F); // fixture 2
    REQUIRE(count(log.str(), "Fortran routine 'sdot'") == 1);
    REQUIRE(fortranTag(LP64) == 1); // DOUBLE PRECISION is the same under every convention
}

TEST_CASE("A Fortran routine nothing serves aborts with its name", "[fortran_names][gap][death]") {
    auto& table = freshTable(&fixture2AsBaseline);
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    const auto unserved = runAborting([] { (void)blasius_dnrm2_(&k3, kOnes, &k1); });
    REQUIRE(unserved.aborted);
    REQUIRE(count(unserved.output, "dnrm2") >= 1);

    REQUIRE(count(unserved.output, "it has no info to report that through; to serve it, set baseline=") == 1);

    // XERBLA's INFO is an input, which the caller may keep in read-only memory.
    const auto handler = runAborting([] { blasius_xerbla_("DGETRF", &k3, 6); });
    REQUIRE(handler.aborted);
    REQUIRE(count(handler.output, "it has no info to report that through") == 1);

    table.setOnMissing(OnMissing::Abort);
    const auto gap = runAborting([] { (void)blasius_dasum_(&k3, kOnes, &k1); });
    REQUIRE(gap.aborted);
    REQUIRE(count(gap.output, "dasum") >= 1);
}

TEST_CASE("An Unserved Fortran routine sets INFO, touches nothing else and logs once", "[fortran_names][gap]") {
    auto& table = freshTable(&fixture2AsBaseline);
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.swap(fixture(1, ILP64)).has_value());
    const LogCapture log;
    for (int call = 0; call < 3; ++call) {
        std::array<double, 2> z{1.5, 2.5};
        std::int32_t info = 0;
        blasius_dlasq2_(&k3, z.data(), &info);
        REQUIRE(info == BLASIUS_LAPACK_INFO_UNSERVED);
        std::int64_t info64 = 0;
        blasius_dlasq2_64_(&k3l, z.data(), &info64);
        REQUIRE(info64 == std::int64_t{BLASIUS_LAPACK_INFO_UNSERVED});

        info = 0;
        blasius_dgetrs_("N", &k3, &k1, kOnes, &k3, &k1, z.data(), &k3, &info, 1);
        REQUIRE(info == BLASIUS_LAPACK_INFO_UNSERVED);
        info64 = 0;
        blasius_dgetrs_64_("N", &k3l, &k1l, kOnes, &k3l, &k1l, z.data(), &k3l, &info64, 1);
        REQUIRE(info64 == std::int64_t{BLASIUS_LAPACK_INFO_UNSERVED});
        REQUIRE((z[0] == 1.5 && z[1] == 2.5));

        checkReports(&blasius_zgedmdq_, 35, LP64);
        checkReports(&blasius_zgedmdq_64_, 35, ILP64);
    }
    for (const std::string routine : {"dlasq2", "dgetrs", "zgedmdq"}) {
        for (const std::string width : {"lp64", "ilp64"}) {
            std::string line = "routine '" + routine;
            line += "' (" + width + ") is unserved: missing from the active provider '" FORTRAN_PROVIDER_1;
            line += "' and from the baseline provider '" FORTRAN_PROVIDER_2 "'; it sets INFO to BLASIUS_LAPACK_INFO_UNSERVED (";
            REQUIRE(count(log.str(), line) == 1);
        }
    }

    // Another provider is another pair, here one that is its own baseline.
    REQUIRE(table.swap(fixture(2, LP64)).has_value());
    checkReports(&blasius_zgedmdq_, 35, LP64);
    checkReports(&blasius_zgedmdq_, 35, LP64);
    REQUIRE(count(log.str(), "routine 'zgedmdq' (lp64) is unserved") == 2);
    REQUIRE(count(log.str(), "is unserved") == 7);
}

TEST_CASE("The Unserved stub of every Fortran routine writes INFO alone", "[fortran_names][gap]") {
    std::size_t reporting = 0;
    for (std::size_t i = 0; i < detail::kFortranRoutineCount; ++i) {
        const auto& routine = detail::kFortranRoutines[i];
        INFO(routine.name);
        for (const auto width : {LP64, ILP64}) {
            void* stub = detail::unservedStub(static_cast<detail::FortranRoutine>(i), width);
            REQUIRE((stub != nullptr) == (routine.info != 0));
            if (stub != nullptr) { checkReports(reinterpret_cast<void (*)()>(stub), routine.info, width); }
        }
        if (routine.info != 0) { ++reporting; }
    }
    REQUIRE(reporting == 1522);
}

TEST_CASE("fortran.unserved=abort and on_missing=abort abort a routine that has INFO", "[fortran_names][gap][death]") {
    using choice = cfg::fortran_unserved;
    auto& table = freshTable(&fixture2AsBaseline);
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.swap(fixture(1, ILP64)).has_value());
    const auto call = [] {
        std::int32_t info = 0;
        blasius_dlasq2_(&k3, nullptr, &info);
    };
    const auto call64 = [] {
        std::int64_t info = 0;
        blasius_dlasq2_64_(&k3l, nullptr, &info);
    };
    const auto no_info = [] { (void)blasius_dnrm2_(&k3, kOnes, &k1); };

    REQUIRE_FALSE(runAborting(call).aborted); // the default
    REQUIRE_FALSE(runAborting(call64).aborted);

    setUnserved(choice::abort);
    for (const auto& result : {runAborting(call), runAborting(call64)}) {
        REQUIRE(result.aborted);
        REQUIRE(count(result.output, "cannot dispatch 'dlasq2'") == 1);
        REQUIRE(count(result.output, "fortran.unserved=abort; to serve it, set baseline=") == 1);
    }
    REQUIRE(runAborting(no_info).aborted);

    for (const auto mode : {choice::info, choice::abort}) {
        setUnserved(mode);
        table.setOnMissing(OnMissing::Abort);
        for (const auto& result : {runAborting(call), runAborting(call64), runAborting(no_info)}) {
            REQUIRE(result.aborted);
            REQUIRE(count(result.output, "on_missing=abort") == 1);
        }
        table.setOnMissing(OnMissing::Baseline);
    }
}

TEST_CASE("A change of fortran.unserved reaches the routines not called yet", "[fortran_names][gap][death]") {
    // As a change of on_missing does: an entry is decided once.
    auto& table = freshTable();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    checkReports(&blasius_zgedmdq_, 35, LP64);
    setUnserved(cfg::fortran_unserved::abort);
    checkReports(&blasius_zgedmdq_, 35, LP64);
    const auto late = runAborting([] {
        std::int32_t info = 0;
        blasius_dlasq2_(&k3, nullptr, &info);
    });
    REQUIRE(late.aborted);
    setUnserved(cfg::fortran_unserved::info);
    std::int32_t info = 0;
    blasius_dlasq2_(&k3, nullptr, &info);
    REQUIRE(info == BLASIUS_LAPACK_INFO_UNSERVED);
}

TEST_CASE("Fortran calls racing Swaps always reach one of the providers", "[fortran_names][swap][race]") {
    auto& table = freshTable();
    REQUIRE(table.swap(fixture(1, LP64)).has_value());
    REQUIRE(table.swap(fixture(1, ILP64)).has_value());
    std::atomic<bool> stop{false};
    std::atomic<int> wrong{0};
    std::atomic<int> started{0};
    std::vector<std::thread> callers;
    callers.reserve(3);
    for (int i = 0; i < 3; ++i) {
        callers.emplace_back([&] {
            for (bool first = true; !stop.load(); first = false) {
                const double tag = fortranTag(LP64);
                if (tag != 1.0 && tag != 2.0) { ++wrong; }
                const double wide = callWide(&blasius_cgedmdq_, first ? Lengths::Left_out : Lengths::Passed);
                if (wide != 1e6 && wide != 2e6) { ++wrong; }
                if (fortranTag(ILP64) != 1.0) { ++wrong; }
                if (first) { ++started; }
            }
        });
    }
    while (started.load() < 3) {
        std::this_thread::yield();
    }
    bool swapped = true;
    for (int i = 0; i < 200; ++i) {
        swapped = table.swap(fixture((i % 2) + 1, LP64)).has_value() && swapped;
    }
    stop = true;
    for (auto& caller : callers) {
        caller.join();
    }
    REQUIRE(swapped);
    REQUIRE(wrong.load() == 0);
}
