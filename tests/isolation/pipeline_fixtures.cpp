// SPDX-License-Identifier: Apache-2.0
/**
 * @file pipeline_fixtures.cpp
 * @brief Provider load pipeline fixtures: fake providers
 *        through the real Swap prepare and the real stubs.
 *
 * Usage: blasius_pipeline_fixtures <scenario> <with|without>
 *
 * Each scenario runs in a forked child, so every one starts from a
 * process with nothing loaded and a crash or abort is an observable
 * outcome. `with` must give the right result and introspection;
 * `without` drops the hook (or the preset fact) and must reproduce the
 * failure: a wrong result, a crash or an abort. That proves each hook
 * matters.
 *
 * The executable exports its prefixed stubs (ENABLE_EXPORTS) and links a
 * stand-in for `libblasius_override` (fixtures/pp_override.c), so
 * BLASius's plain cblas_* names are in global scope: the process in
 * which stub capture can happen (ADR 0002).
 *
 * Exit codes: 0 pass, 1 fail, 4 skip (an opt-in provider is absent).
 */
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "blasius_test_nocore.h"
#include "dispatch_table.hpp"
#include "logging.hpp"
#include "provider_isolation.hpp"
#include "test_presets.hpp"

using namespace blasius;
namespace cfg = blasius::config;

extern "C" {
double blasius_cblas_ddot(int n, const double* x, int incx, const double* y, int incy);
double blasius_cblas_ddot_64(long long n, const double* x, long long incx, const double* y, long long incy);
double blasius_cblas_dnrm2_64(long long n, const double* x, long long incx);
}

namespace {

constexpr auto LP64 = cfg::IndexWidth::LP64;
constexpr auto ILP64 = cfg::IndexWidth::ILP64;

// Child exit codes.
constexpr int kCorrect = 0;
constexpr int kWrong = 3;
constexpr int kCheckFailed = 4;
constexpr int kSkip = 5;

bool g_with = true;
const double kOne = 1.0;

[[noreturn]] void fail(const std::string& what) {
    std::fprintf(stderr, "CHECK FAILED: %s\n", what.c_str());
    std::fflush(nullptr);
    _exit(kCheckFailed);
}

/** @brief Introspection checks apply to the `with` variant only. */
void check(bool cond, const std::string& what) {
    if (g_with && !cond) { fail(what); }
}

cfg::ProviderConfig provider(const char* path, cfg::IndexWidth width, std::string word = {}) {
    cfg::ProviderConfig c{.lib_path = path, .index_width = width};
    c.provider = std::move(word);
    return c;
}

const char* name(cfg::IndexWidth w) { return w == ILP64 ? "ilp64" : "lp64"; }

void printPrepare(const cfg::ProviderConfig& c) {
    const auto info = DispatchTable::instance().slotInfo(c.index_width);
    const auto& iso = info.isolation;
    std::printf("prepare %s (%s): %.3f ms [open %.3f, prime %.3f, rebind %.3f, init %.3f] objects=%zu rebound=%zu%s\n", c.lib_path.c_str(),
                name(c.index_width), iso.prepare_ns / 1e6, iso.open_ns / 1e6, iso.prime_ns / 1e6, iso.rebind_ns / 1e6, iso.init_ns / 1e6,
                iso.owned_objects, iso.rebound_slots, info.binding_mode == BindingMode::DynamicLink ? " dynamic-link" : "");
}

void swapOk(const cfg::ProviderConfig& c) {
    const auto st = toStatus(DispatchTable::instance().swap(c));
    if (st != Status::Ok) { fail(std::string{"swap to "} + c.lib_path + ": " + to_string(st)); }
    printPrepare(c);
}

void openGlobal(const char* path) {
    if (dlopen(path, RTLD_NOW | RTLD_GLOBAL) == nullptr) { fail(std::string{"dlopen "} + path + ": " + dlerror()); }
}

/** @brief The scenario's verdict on its one observed result. */
int verdict(double got, double want) {
    std::printf("result %.0f, want %.0f\n", got, want);
    return got == want ? kCorrect : kWrong;
}

// ------------------------------------------------------------------ scenarios

/**
 * @brief Stub capture: an ILP64 provider with plain names calls cblas_ddot by name; the LP64 stub
 *        in global scope captures it and runs the LP64 provider.
 */
int stubCapture() {
    swapOk(provider(PP_Q32, LP64));
    swapOk(provider(PP_P64, ILP64));
    const auto info = DispatchTable::instance().slotInfo(ILP64);
    check(info.isolation.rebound && info.isolation.rebound_slots > 0, "rebinding repointed the captured slot");
    return verdict(blasius_cblas_dnrm2_64(3, &kOne, 1), 1003);
}

/**
 * @brief Cross-provider capture: another copy in global scope (a wheel's RTLD_GLOBAL load) defines
 *        the provider's internal kernel name.
 */
int crossProvider() {
    openGlobal(PP_G32);
    swapOk(provider(PP_P32, LP64));
    return verdict(blasius_cblas_ddot(3, &kOne, 1, &kOne, 1), 1003);
}

/**
 * @brief Constructor window: a global OpenBLAS-shaped copy captures the constructor's
 *        gotoblas_init; only the init hook repairs it.
 */
int ctorWindow() {
    openGlobal(PP_GOTO_G);
    auto c = provider(PP_GOTO_P, LP64, "fake-openblas");
    c.init = g_with ? presets::InitHook::GotoblasInit : presets::InitHook::None;
    swapOk(c);
    check(DispatchTable::instance().slotInfo(LP64).isolation.initialised, "init hook ran");
    return verdict(blasius_cblas_ddot(3, &kOne, 1, &kOne, 1), 1003);
}

/**
 * @brief Lazily self-loading provider: its layer appears only on the first call, so rebinding sees
 *        it only when the prime hook made that call first.
 */
int lazyPrime() {
    swapOk(provider(PP_Q32, LP64));
    auto c = provider(PP_LAZY, ILP64, "fake-mkl");
    c.prime = g_with ? presets::PrimeHook::CblasDdotN1 : presets::PrimeHook::None;
    swapOk(c);
    const auto info = DispatchTable::instance().slotInfo(ILP64);
    check(info.isolation.primed && info.isolation.owned_objects >= 2, "prime mapped the layer before rebinding");
    return verdict(blasius_cblas_dnrm2_64(3, &kOne, 1), 1003);
}

/**
 * @brief Same provider in both widths under the same names: refused; without the fact, the ILP64
 *        copy's constructor runs against the global LP64 copy.
 */
int sameNames() {
    openGlobal(PP_SAME32); // e.g. a wheel loaded it RTLD_GLOBAL
    auto lp = provider(PP_SAME32, LP64, "fake-same");
    lp.same_names_both_widths = g_with;
    swapOk(lp);
    check(DispatchTable::instance().slotInfo(LP64).binding_mode == BindingMode::DynamicLink, "adopted LP64 reports dynamic link");
    swapOk(provider(PP_Q64, ILP64));

    auto ilp = provider(PP_SAME64, ILP64, "fake-same");
    ilp.same_names_both_widths = g_with;
    const auto st = toStatus(DispatchTable::instance().swap(ilp));
    if (g_with) {
        check(st == Status::RefusedSameNamesBothWidths, std::string{"refused with its own status, got "} + to_string(st));
        const auto info = DispatchTable::instance().slotInfo(ILP64);
        check(info.library_path == PP_Q64, "old ILP64 provider kept");
        check(info.last_failure_status == Status::RefusedSameNamesBothWidths && info.last_failure.find("fake-same") != std::string::npos,
              "introspection says why: " + info.last_failure);
        std::printf("refusal: %s\n", info.last_failure.c_str());
        return verdict(blasius_cblas_ddot_64(3, &kOne, 1, &kOne, 1), 3003);
    }
    if (st != Status::Ok) { fail("swap without the fact"); }
    return verdict(blasius_cblas_ddot_64(3, &kOne, 1, &kOne, 1), 5003);
}

// ----------------------------------------------------- OpenMP runtimes
//
// Fixtures: libomp-ppa.so and libomp-ppb.so (two copies of an LLVM-family runtime), libiomp5.so (a
// third), a libgomp stand-in. Each registers itself on first use and aborts with `OMP: Error #15`
// beside a different copy, as the real ones do. `without` turns the check off, and the second
// runtime must abort.

/** @brief An OpenMP-served fixture: the serving runtime is measured, not stated by a preset. */
cfg::ProviderConfig ompProvider(const char* path, cfg::IndexWidth width, std::string word) {
    auto c = provider(path, width, std::move(word));
    c.thread_control = presets::ThreadControl::Openmp;
    return c;
}

/** @brief The MKL-shaped provider: maps libiomp5 and its layer at the prime call, starts nothing. */
cfg::ProviderConfig lazyOmpProvider() {
    auto c = ompProvider(PP_OMP_LAZY, ILP64, "fake-mkl-intel");
    c.prime = presets::PrimeHook::CblasDdotN1;
    return c;
}

/** @brief The LP64 call on a started fixture, through the real stub: starts its runtime. */
void startLp64(double want) {
    if (blasius_cblas_ddot(3, &kOne, 1, &kOne, 1) != want) { fail("the LP64 provider answered wrongly"); }
}

/** @brief A refusal's checks: its status, both runtimes named, the old ILP64 provider still serving. */
int refusedAndKept(Status st, const char* kept, const char* ours, const char* theirs) {
    if (g_with) {
        check(st == Status::RefusedOpenMpFamily, std::string{"refused with its own status, got "} + to_string(st));
        const auto info = DispatchTable::instance().slotInfo(ILP64);
        check(info.library_path == kept, "old ILP64 provider kept");
        check(info.last_failure_status == Status::RefusedOpenMpFamily, "introspection reports the refusal");
        check(info.last_failure.find(ours) != std::string::npos && info.last_failure.find(theirs) != std::string::npos,
              "introspection names both runtime objects: " + info.last_failure);
        std::printf("refusal: %s\n", info.last_failure.c_str());
        return verdict(blasius_cblas_ddot_64(3, &kOne, 1, &kOne, 1), 3003);
    }
    if (st != Status::Ok) { fail("swap without the check"); }
    // The second runtime starts: OMP: Error #15, an abort.
    return verdict(blasius_cblas_ddot_64(3, &kOne, 1, &kOne, 1), 7003);
}

/**
 * @brief Two fixtures that each carry their own libomp copy: the second is refused, though both
 *        are LLVM-family and so were the same family.
 */
int ompTwoRuntimes() {
    swapOk(ompProvider(PP_OMP_A, LP64, "fake-aocl"));
    startLp64(6003);
    swapOk(provider(PP_Q64, ILP64));
    const auto st = toStatus(DispatchTable::instance().swap(ompProvider(PP_OMP_B, ILP64, "fake-second-libomp")));
    return refusedAndKept(st, PP_Q64, "libomp-ppb.so", "libomp-ppa.so");
}

/**
 * @brief AOCL (its own libomp, started) Active, then a Swap to MKL INTEL, whose libiomp5 appears
 *        only at its prime call: refused, the old providers keep serving, no OMP: Error #15.
 *
 * The same under KMP_DUPLICATE_LIB_OK=True (a second CTest entry): BLASius refuses on its own.
 */
int ompAoclThenMkl() {
    swapOk(ompProvider(PP_OMP_A, LP64, "fake-aocl"));
    startLp64(6003);
    swapOk(provider(PP_Q64, ILP64));
    const auto st = toStatus(DispatchTable::instance().swap(lazyOmpProvider()));
    if (g_with) { startLp64(6003); } // the LP64 provider is untouched
    return refusedAndKept(st, PP_Q64, "libiomp5.so", "libomp-ppa.so");
}

/**
 * @brief A Consumer's own runtime has started (nothing of BLASius's serves it): a provider on a
 *        different copy is refused, one on that copy is not.
 */
int ompConsumerStarted() {
    void* own = dlopen(PP_RT_A, RTLD_NOW | RTLD_LOCAL);
    if (own == nullptr) { fail(std::string{"dlopen the Consumer's runtime: "} + dlerror()); }
    reinterpret_cast<void (*)()>(dlsym(own, "__kmpc_fork_call"))(); // the Consumer's first parallel region
    swapOk(provider(PP_Q64, ILP64));
    const auto st = toStatus(DispatchTable::instance().swap(ompProvider(PP_OMP_B, ILP64, "fake-second-libomp")));
    if (g_with) {
        // The copy the Consumer started may serve a provider.
        swapOk(ompProvider(PP_OMP_A, LP64, "fake-aocl"));
        startLp64(6003);
    }
    return refusedAndKept(st, PP_Q64, "libomp-ppb.so", "libomp-ppa.so");
}

/**
 * @brief MKL INTEL first (libiomp5 started, in global scope), then AOCL: its `__kmpc_*` bind to
 *        libiomp5, which serves both providers. Accepted; its own libomp is mapped and idle.
 */
int ompCapture() {
    swapOk(lazyOmpProvider());
    if (blasius_cblas_ddot_64(3, &kOne, 1, &kOne, 1) != 7003) { fail("MKL INTEL"); }
    swapOk(ompProvider(PP_OMP_A, LP64, "fake-aocl"));
    const auto lp = DispatchTable::instance().slotInfo(LP64);
    const auto ilp = DispatchTable::instance().slotInfo(ILP64);
    check(lp.serving_runtime.find("libiomp5.so") != std::string::npos, "AOCL's serving runtime is libiomp5: " + lp.serving_runtime);
    check(ilp.serving_runtime.find("libiomp5.so") != std::string::npos, "MKL's serving runtime is libiomp5: " + ilp.serving_runtime);
    std::ifstream maps("/proc/self/maps");
    std::stringstream mapped;
    mapped << maps.rdbuf();
    check(mapped.str().find("libomp-ppa.so") != std::string::npos, "AOCL's own libomp is mapped, and idle");
    startLp64(6003); // runs on libiomp5: no Error #15
    return verdict(blasius_cblas_ddot_64(3, &kOne, 1, &kOne, 1), 7003);
}

/** @brief A libgomp-served provider beside one LLVM-family runtime: accepted. */
int ompGnuBeside() {
    swapOk(ompProvider(PP_OMP_A, LP64, "fake-aocl"));
    startLp64(6003);
    swapOk(ompProvider(PP_OMP_GNU, ILP64, "fake-openblas-gomp"));
    const auto ilp = DispatchTable::instance().slotInfo(ILP64);
    check(ilp.serving_runtime.find("libgomp-pp.so") != std::string::npos, "the libgomp stand-in serves it: " + ilp.serving_runtime);
    return verdict(blasius_cblas_ddot_64(3, &kOne, 1, &kOne, 1), 8003);
}

/** @brief A second runtime that is mapped and never starts is no conflict. */
int ompIdleMapped() {
    swapOk(ompProvider(PP_OMP_A, LP64, "fake-aocl"));
    startLp64(6003);
    if (dlopen(PP_RT_B, RTLD_NOW | RTLD_GLOBAL) == nullptr) { fail(std::string{"dlopen the idle runtime: "} + dlerror()); }
    swapOk(provider(PP_Q64, ILP64));
    return verdict(blasius_cblas_ddot_64(3, &kOne, 1, &kOne, 1), 3003);
}

// ------------------------------------------------ ArmPL `_mp` runtime preload
//
// Stand-ins for libarmpl_lp64_mp.so: a threaded file that leaves GOMP_parallel (GNU build) or
// __kmpc_fork_call (LLVM build) undefined and has no DT_NEEDED on a runtime, with the runtime in the
// same directory as libgomp.so.1 or libomp.so, the names the preload looks for. `with` preloads it;
// `without` drops the preload, and the file does not load.

/** @brief An `armpl` fixture of one family: the `_mp` file's config, preload on when `with`. */
cfg::ProviderConfig armplMp(const std::string& dir, cfg::IndexWidth width, presets::OpenMpFamily family) {
    auto c = provider("", width, "armpl");
    c.lib_path = dir + (width == ILP64 ? "/libarmpl_ilp64_mp.so" : "/libarmpl_lp64_mp.so");
    c.thread_control = presets::ThreadControl::Openmp;
    c.openmp_family = family;
    c.preload_runtime = g_with;
    return c;
}

/** @brief Whether `needle` is mapped in this process. */
bool mapped(const std::string& needle) {
    std::ifstream maps("/proc/self/maps");
    std::stringstream text;
    text << maps.rdbuf();
    return text.str().find(needle) != std::string::npos;
}

/** @brief A Swap that must load: `without` the preload it fails, which is this scenario's wrong result. */
int armplLoad(const cfg::ProviderConfig& c, const char* runtime, double want) {
    const auto st = toStatus(DispatchTable::instance().swap(c));
    if (!g_with) {
        std::printf("swap without the preload: %s (%s)\n", to_string(st),
                    DispatchTable::instance().slotInfo(c.index_width).last_failure.c_str());
        return st == Status::Ok ? kCorrect : kWrong;
    }
    if (st != Status::Ok) { fail(std::string{"swap to "} + c.lib_path + ": " + to_string(st)); }
    const auto info = DispatchTable::instance().slotInfo(c.index_width);
    check(info.library_path == c.lib_path, "introspection names the _mp file: " + info.library_path);
    check(info.serving_runtime.find(runtime) != std::string::npos, "introspection names its serving runtime: " + info.serving_runtime);
    std::printf("serving runtime: %s\n", info.serving_runtime.c_str());
    // The provider's parallel region (a call with n > 1) reaches the preloaded runtime.
    return verdict(c.index_width == ILP64 ? blasius_cblas_ddot_64(3, &kOne, 1, &kOne, 1) : blasius_cblas_ddot(3, &kOne, 1, &kOne, 1), want);
}

/** @brief The GNU build: libgomp.so.1 is preloaded, and introspection names it as the serving runtime. */
int armplMpGnu() {
    if (dlsym(RTLD_DEFAULT, "GOMP_parallel") != nullptr) { fail("a libgomp is already in the process"); }
    return armplLoad(armplMp(PP_ARM_GNU, LP64, presets::OpenMpFamily::Gnu), "libgomp.so.1", 10003);
}

/** @brief The preloaded runtime follows `openmp_family`: an LLVM-family build gets libomp, not libgomp. */
int armplMpLlvm() {
    if (dlsym(RTLD_DEFAULT, "__kmpc_fork_call") != nullptr) { fail("an LLVM-family runtime is already in the process"); }
    const auto rc = armplLoad(armplMp(PP_ARM_LLVM, LP64, presets::OpenMpFamily::Llvm), "libomp.so", 10003);
    check(!mapped("libgomp.so.1"), "no libgomp was preloaded for an LLVM-family build");
    return rc;
}

/**
 * @brief threading=serial: the serial file loads and nothing is preloaded (no runtime of either family
 *        is mapped, and none is in global scope).
 */
int armplSerial() {
    auto c = provider("", LP64, "armpl");
    c.lib_path = std::string{PP_ARM_GNU} + "/libarmpl_lp64.so";
    c.thread_control = presets::ThreadControl::Openmp;
    c.openmp_family = presets::OpenMpFamily::Gnu;
    c.preload_runtime = false; // as discovery sets it for the serial file
    swapOk(c);
    check(!mapped("libgomp.so.1"), "no runtime was preloaded for the serial file");
    check(dlsym(RTLD_DEFAULT, "GOMP_parallel") == nullptr, "no GOMP_parallel in global scope");
    check(DispatchTable::instance().slotInfo(LP64).library_path == c.lib_path, "the serial file serves");
    return verdict(blasius_cblas_ddot(3, &kOne, 1, &kOne, 1), 11003);
}

/**
 * @brief An LLVM-family provider already serves (AOCL's own libomp, started): the `_mp` file's
 *        libomp.so is a different object, so its preload is refused before any dlopen.
 *
 * `without` the check, libomp.so is preloaded, and its first parallel region aborts with Error #15.
 */
int armplLlvmConflict() {
    swapOk(ompProvider(PP_OMP_A, LP64, "fake-aocl"));
    startLp64(6003);
    swapOk(provider(PP_Q64, ILP64));
    auto c = armplMp(PP_ARM_LLVM, ILP64, presets::OpenMpFamily::Llvm);
    c.preload_runtime = true; // this scenario varies the check, not the preload
    const auto st = toStatus(DispatchTable::instance().swap(c));
    if (g_with) { check(!mapped("fake_armpl/llvm/lib/libomp.so"), "refused before the dlopen: libomp.so was never mapped"); }
    return refusedAndKept(st, PP_Q64, "libomp.so", "libomp-ppa.so");
}

/** @brief The `_mp` file's runtime cannot be preloaded (refused): where the preset allows, the serial file serves, with a Warning. */
int armplFallbackRefused() {
    swapOk(ompProvider(PP_OMP_A, LP64, "fake-aocl"));
    startLp64(6003);
    auto c = armplMp(PP_ARM_LLVM, ILP64, presets::OpenMpFamily::Llvm);
    c.preload_runtime = true;
    if (g_with) { c.serial_fallback = std::string{PP_ARM_LLVM} + "/libarmpl_ilp64.so"; }
    std::ostringstream log;
    auto* old = std::cerr.rdbuf(log.rdbuf());
    const auto st = toStatus(DispatchTable::instance().swap(c));
    std::cerr.rdbuf(old);
    if (!g_with) { return st == Status::Ok ? kCorrect : kWrong; }
    if (st != Status::Ok) { fail(std::string{"swap with a serial fallback: "} + to_string(st)); }
    const auto info = DispatchTable::instance().slotInfo(ILP64);
    check(info.library_path == std::string{PP_ARM_LLVM} + "/libarmpl_ilp64.so", "the serial file serves: " + info.library_path);
    check(log.str().find("serving the serial file") != std::string::npos && log.str().find("blasius[warning]") != std::string::npos,
          "a Warning says so: " + log.str());
    check(!mapped("fake_armpl/llvm/lib/libomp.so"), "the runtime was not preloaded");
    return verdict(blasius_cblas_ddot_64(3, &kOne, 1, &kOne, 1), 13003);
}

/**
 * @brief The `_mp` file will not open even with nothing to preload (no runtime family: macOS's
 *        unresolved @rpath/libomp.dylib stands in for it): the serial file serves, with a Warning.
 */
int armplFallbackOpen() {
    auto c = armplMp(PP_ARM_GNU, ILP64, presets::OpenMpFamily::None); // nothing to preload: GOMP_parallel is undefined
    c.preload_runtime = true;
    if (g_with) { c.serial_fallback = std::string{PP_ARM_GNU} + "/libarmpl_ilp64.so"; }
    std::ostringstream log;
    auto* old = std::cerr.rdbuf(log.rdbuf());
    const auto st = toStatus(DispatchTable::instance().swap(c));
    std::cerr.rdbuf(old);
    if (!g_with) { return st == Status::Ok ? kCorrect : kWrong; }
    if (st != Status::Ok) { fail(std::string{"swap with a serial fallback: "} + to_string(st)); }
    check(log.str().find("serving the serial file") != std::string::npos, "a Warning says so: " + log.str());
    check(DispatchTable::instance().slotInfo(ILP64).library_path == std::string{PP_ARM_GNU} + "/libarmpl_ilp64.so",
          "the serial file serves");
    return verdict(blasius_cblas_ddot_64(3, &kOne, 1, &kOne, 1), 13003);
}

/** @brief Whether `armpl` is offered on this host: only linux-aarch64 and macos-arm64 have the preset. */
bool armplOffered() {
    const auto platform = cfg::hostPlatform();
    return platform && presets::find_facts(presets::Provider::Armpl, *platform) != nullptr;
}

/** @brief Discovery over a fake root and a fake environment, for the `armpl` word. */
void armplDiscovery(const std::string& root, const std::string& libraries) {
    providers::DiscoveryContext ctx;
    ctx.root = root;
    ctx.loader = false;
    ctx.binding = [](std::string_view, cfg::IndexWidth) { return std::optional<std::string>{}; };
    ctx.env = [libraries](const char* name) -> const char* {
        return std::string_view{name} == "ARMPL_LIBRARIES" && !libraries.empty() ? libraries.c_str() : nullptr;
    };
    DispatchTable::instance().setDiscovery(std::move(ctx));
}

/** @brief A Swap to the `armpl` word at LP64, with the keys of `spec` as stated. */
Status swapArmplWord(const provider_spec& spec) {
    const auto choice = DispatchTable::instance().resolver().preview(
        cfg::field::provider, cfg::make_slot(cfg::surface::dense, cfg::width::lp64), cfg::width::lp64, spec);
    if (!choice) { fail("no choice for armpl"); }
    return toStatus(DispatchTable::instance().swapTo(LP64, *choice));
}

/**
 * @brief The `armpl` word end to end: discovery finds the install, the default is the `_mp` file, and its
 *        runtime is preloaded from the install's own directory (the preset says so).
 */
int armplWord() {
    if (!armplOffered()) {
        std::printf("skip: the armpl preset is offered on linux-aarch64 and macos-arm64; this host has none\n");
        return kSkip;
    }
    if (dlsym(RTLD_DEFAULT, "GOMP_parallel") != nullptr) { fail("a libgomp is already in the process"); }
    armplDiscovery(PP_ARM_ROOT, "");
    provider_spec spec;
    spec.name = "armpl";
    const auto st = swapArmplWord(spec);
    if (st != Status::Ok) { fail(std::string{"swap to armpl: "} + to_string(st)); }
    const auto info = DispatchTable::instance().slotInfo(LP64);
    check(info.library_path == std::string{PP_ARM_GNU} + "/libarmpl_lp64_mp.so", "the default is the _mp file: " + info.library_path);
    check(info.serving_runtime.find("libgomp.so.1") != std::string::npos,
          "introspection names the serving runtime: " + info.serving_runtime);
    return verdict(blasius_cblas_ddot(3, &kOne, 1, &kOne, 1), 10003);
}

/** @brief `armpl,threading=serial` through the word: the serial file, and nothing preloaded. */
int armplWordSerial() {
    if (!armplOffered()) {
        std::printf("skip: the armpl preset is offered on linux-aarch64 and macos-arm64; this host has none\n");
        return kSkip;
    }
    armplDiscovery(PP_ARM_ROOT, "");
    provider_spec spec;
    spec.name = "armpl";
    spec.threading = blasius::threading::serial;
    const auto st = swapArmplWord(spec);
    if (st != Status::Ok) { fail(std::string{"swap to armpl,threading=serial: "} + to_string(st)); }
    check(DispatchTable::instance().slotInfo(LP64).library_path == std::string{PP_ARM_GNU} + "/libarmpl_lp64.so", "the serial file serves");
    check(!mapped("libgomp.so.1"), "nothing was preloaded");
    return verdict(blasius_cblas_ddot(3, &kOne, 1, &kOne, 1), 11003);
}

/**
 * @brief The real libarmpl_lp64_mp.so, opt-in: `-DBLASIUS_TEST_ARMPL_DIR=<install>/lib` on an aarch64 host
 *        (or under qemu-aarch64-static). Deferred where ArmPL is not installed: ArmPL ships under Arm's own
 *        licence, so BLASius never fetches it. Exit 4 (skip) says so.
 */
int armplReal() {
    const std::string dir = PP_ARMPL_DIR;
    if (dir.empty()) {
        std::printf("skip: no ArmPL install configured (cmake -DBLASIUS_TEST_ARMPL_DIR=<armpl>/lib, on aarch64)\n");
        return kSkip;
    }
    if (!armplOffered()) {
        std::printf("skip: ArmPL runs on linux-aarch64 and macos-arm64; this host has no armpl preset\n");
        return kSkip;
    }
    if (dlsym(RTLD_DEFAULT, "GOMP_parallel") != nullptr || dlsym(RTLD_DEFAULT, "__kmpc_fork_call") != nullptr) {
        fail("an OpenMP runtime is already in the process: the preload is not exercised");
    }
    armplDiscovery("", dir);
    provider_spec spec;
    spec.name = "armpl";
    const auto st = swapArmplWord(spec);
    if (st != Status::Ok) { fail(std::string{"swap to armpl: "} + to_string(st)); }
    const auto info = DispatchTable::instance().slotInfo(LP64);
    check(info.library_path.find("libarmpl_lp64_mp.so") != std::string::npos, "the default is the _mp file: " + info.library_path);
    check(!info.serving_runtime.empty(), "introspection names a serving runtime");
    std::printf("armpl: %s, serving runtime %s\n", info.library_path.c_str(), info.serving_runtime.c_str());

    // cblas_dgemm: C = A * B with A = [[1,2],[3,4]], B = [[5,6],[7,8]] (column-major), at a size that
    // is correct whether or not threads are used.
    const auto gemm = DispatchTable::instance().lookup("cblas_dgemm", LP64);
    const auto gesv = DispatchTable::instance().lookup("LAPACKE_dgesv", LP64);
    if (gemm.fn == nullptr || gesv.fn == nullptr) { fail("ArmPL has no cblas_dgemm or LAPACKE_dgesv"); }
    constexpr int kColMajor = 102;
    constexpr int kNoTrans = 111;
    using Gemm = void (*)(int, int, int, int, int, int, double, const double*, int, const double*, int, double, double*, int);
    const double a[4] = {1, 3, 2, 4};
    const double b[4] = {5, 7, 6, 8};
    double c[4] = {0, 0, 0, 0};
    reinterpret_cast<Gemm>(gemm.fn)(kColMajor, kNoTrans, kNoTrans, 2, 2, 2, 1.0, a, 2, b, 2, 0.0, c, 2);
    const double want[4] = {19, 43, 22, 50};
    for (int i = 0; i < 4; ++i) {
        if (c[i] != want[i]) { fail("cblas_dgemm is wrong at " + std::to_string(i)); }
    }
    // LAPACKE_dgesv: solve A x = rhs with A = [[2,0],[0,4]], rhs = (2, 8): x = (1, 2).
    using Gesv = int (*)(int, int, int, double*, int, int*, double*, int);
    double m[4] = {2, 0, 0, 4};
    double rhs[2] = {2, 8};
    int ipiv[2] = {0, 0};
    if (reinterpret_cast<Gesv>(gesv.fn)(kColMajor, 2, 1, m, 2, ipiv, rhs, 2) != 0 || rhs[0] != 1.0 || rhs[1] != 2.0) {
        fail("LAPACKE_dgesv is wrong");
    }
    return kCorrect;
}

/**
 * @brief Named lookup runs the same prepare-time refusals as a Swap, without
 *        publishing: the provider on the second copy is refused and the lookup changes nothing.
 *
 * Without the check the lookup succeeds, and calling the pointer starts the second runtime
 * (OMP: Error #15).
 */
int namedRefusal() {
    swapOk(ompProvider(PP_OMP_A, LP64, "fake-aocl"));
    startLp64(6003);
    swapOk(provider(PP_Q64, ILP64));
    const auto before = DispatchTable::instance().slotInfo(ILP64);

    const auto found = DispatchTable::instance().lookupNamed(ompProvider(PP_OMP_B, ILP64, "fake-second-libomp"), "cblas_ddot");
    if (g_with) {
        check(found.status == Status::RefusedOpenMpFamily, std::string{"refused with its own status, got "} + to_string(found.status));
        check(!found.found(), "a refused lookup returns no pointer");
        check(found.detail.find("libomp-ppb.so") != std::string::npos && found.detail.find("libomp-ppa.so") != std::string::npos,
              "the lookup names both runtimes: " + found.detail);
        const auto info = DispatchTable::instance().slotInfo(ILP64);
        check(info.library_path == PP_Q64, "old ILP64 provider kept");
        check(info.swap_count == before.swap_count, "the Swap counter did not move");
        check(info.last_failure_status == Status::Ok, "a refused lookup is not a failed Swap");
        std::printf("refusal: %s\n", found.detail.c_str());
        return verdict(blasius_cblas_ddot_64(3, &kOne, 1, &kOne, 1), 3003);
    }
    if (!found.found()) { fail("lookup without the check"); }
    using ddot64_t = double(long long, const double*, long long, const double*, long long);
    return verdict(found.as<ddot64_t>()(3, &kOne, 1, &kOne, 1), 7003);
}

/**
 * @brief Already loaded elsewhere (a wheel's RTLD_GLOBAL load): adopted, rebound, and its exports
 *        scanned against global scope; one Warning.
 */
int loadedWheel() {
    swapOk(provider(PP_Q32, LP64));
    openGlobal(PP_P64);
    swapOk(provider(PP_P64, ILP64, "fake-wheel"));
    const auto info = DispatchTable::instance().slotInfo(ILP64);
    check(info.binding_mode == BindingMode::DynamicLink, "introspection reports dynamic link");
    check(info.isolation.collisions > 0 && !info.isolation.collisions_expected, "collision reported at Warning");
    std::printf("collisions: %s\n", info.isolation.collision_note.c_str());
    return verdict(blasius_cblas_dnrm2_64(3, &kOne, 1), 1003);
}

/**
 * @brief Dynamic link: a Consumer's DT_NEEDED mapped the provider first.
 *
 * Adopted through RTLD_NOLOAD, rebound; the collision drops to Info.
 */
int loadedConsumer() {
    swapOk(provider(PP_Q32, LP64));
    if (dlopen(PP_CONSUMER, RTLD_NOW | RTLD_LOCAL) == nullptr) { fail(std::string{"dlopen consumer: "} + dlerror()); }
    swapOk(provider(PP_DEP64, ILP64, "fake-dep"));
    const auto info = DispatchTable::instance().slotInfo(ILP64);
    check(info.binding_mode == BindingMode::DynamicLink, "introspection reports dynamic link");
    check(info.isolation.collisions > 0 && info.isolation.collisions_expected, "collision reported at Info (Consumer's DT_NEEDED)");
    std::printf("collisions: %s\n", info.isolation.collision_note.c_str());
    return verdict(blasius_cblas_dnrm2_64(3, &kOne, 1), 1003);
}

bool sanitized() {
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
    return true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
    return true;
#else
    return false;
#endif
#else
    return false;
#endif
}

/**
 * @brief libmkl_rt in both widths through the whole prepare.
 *
 * Always measured and checked for results; the < 50 ms gate only under BLASIUS_EXPECT_PROVIDER=mkl.
 */
int mklPrepare() {
    const char* env = std::getenv("BLASIUS_MKL_RT");
    const std::string path = env != nullptr ? env : PP_MKL_RT;
    if (access(path.c_str(), R_OK) != 0) {
        std::printf("libmkl_rt not found at '%s'\n", path.c_str());
        return kSkip;
    }
    auto lp = blasius::test::presetConfig("mkl", LP64, path);
    auto ilp = blasius::test::presetConfig("mkl", ILP64, path);
    ilp.suffix = "_64";
    if (!g_with) { lp.prime = ilp.prime = presets::PrimeHook::None; }
    const auto start = std::chrono::steady_clock::now();
    swapOk(lp);
    swapOk(ilp);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("MKL whole prepare, both widths: %.2f ms\n", ms);
    // The 50 ms gate is enforced only on the opt-in run (BLASIUS_EXPECT_PROVIDER=mkl,
    // ideally on a quiet machine); the default run measures and checks results only,
    // so a loaded machine cannot make it flaky.
    const char* expect = std::getenv("BLASIUS_EXPECT_PROVIDER");
    const bool gate = expect != nullptr && std::string_view{expect} == "mkl" && !sanitized();
    if (gate) {
        check(ms < 50.0, "MKL prepare under 50 ms");
    } else if (ms >= 50.0) {
        std::printf("note: over the 50 ms gate; enforced only with BLASIUS_EXPECT_PROVIDER=mkl\n");
    }
    const double x[3] = {1, 2, 3};
    if (blasius_cblas_ddot(3, x, 1, x, 1) != 14.0 || blasius_cblas_ddot_64(3, x, 1, x, 1) != 14.0) { return kWrong; }
    return kCorrect;
}

/**
 * @brief The licence rule is a build-time rule: a provider whose DT_NEEDED
 *        names libquadmath.so.0 loads like any other, with no closure scan, no Warning and no
 *        refusal.
 *
 * The fixture links a stand-in libquadmath.so.0; everything BLASius writes to stderr at the most
 * verbose level is captured and searched. Only a `with` run: there is no hook to drop.
 */
int licenceSilent() {
    setLogLevel(LogLevel::Debug);
    std::FILE* capture = std::tmpfile();
    if (capture == nullptr) { fail("tmpfile"); }
    std::fflush(stderr);
    const int saved = dup(STDERR_FILENO);
    if (saved < 0 || dup2(fileno(capture), STDERR_FILENO) < 0) { fail("redirect stderr"); }
    // Control: proves the capture sees the log stream.
    blasius::log(LogLevel::Info, {}, "capture control line");
    const auto st = toStatus(DispatchTable::instance().swap(provider(PP_QMDEP32, LP64, "fake-quadmath-dep")));
    std::fflush(stderr);
    dup2(saved, STDERR_FILENO);
    close(saved);

    if (st != Status::Ok) { fail(std::string{"swap to the quadmath-dependent provider: "} + to_string(st)); }
    std::ifstream maps("/proc/self/maps");
    std::stringstream mapped;
    mapped << maps.rdbuf();
    check(mapped.str().find("libquadmath.so.0") != std::string::npos, "the provider's DT_NEEDED libquadmath.so.0 was really mapped");

    std::rewind(capture);
    std::string logged;
    for (int c; (c = std::fgetc(capture)) != EOF;) {
        logged.push_back(static_cast<char>(std::tolower(c)));
    }
    std::fclose(capture);
    check(logged.find("capture control line") != std::string::npos, "the capture sees the log stream");
    for (const char* word : {"quadmath", "licen", "lgpl", "closure", "dt_needed"}) {
        check(logged.find(word) == std::string::npos, std::string{"nothing licence-related is logged, found '"} + word + "' in: " + logged);
    }
    std::printf("logged %zu bytes at debug level, none about licences\n", logged.size());
    return verdict(blasius_cblas_ddot(3, &kOne, 1, &kOne, 1), 1003);
}

// ------------------------------------------- real libraries (opt-in)

extern "C" void blasius_cblas_dgemm(int order, int ta, int tb, int m, int n, int k, double alpha, const double* a, int lda, const double* b,
                                    int ldb, double beta, double* c, int ldc);

/**
 * @brief A parallel dgemm of ones through the real LP64 stub: every element of C is k, and the call
 *        starts the serving provider's OpenMP runtime.
 */
bool bigDgemmOk() {
    constexpr int n = 384;
    const std::vector<double> a(static_cast<std::size_t>(n) * n, 1.0);
    std::vector<double> c(static_cast<std::size_t>(n) * n, 0.0);
    constexpr int kColMajor = 102;
    constexpr int kNoTrans = 111;
    blasius_cblas_dgemm(kColMajor, kNoTrans, kNoTrans, n, n, n, 1.0, a.data(), n, a.data(), n, 0.0, c.data(), n);
    return c.front() == n && c.back() == n;
}

/** @brief The real MKL and AOCL (LP64) configs, or the reason this machine has not got them (a skip). */
bool realLibraries(cfg::ProviderConfig& mkl, cfg::ProviderConfig& aocl) {
    const char* env = std::getenv("BLASIUS_MKL_RT");
    const std::string mkl_path = env != nullptr ? env : PP_MKL_RT;
    const std::string aocl_path = std::getenv("BLASIUS_AOCL_LIBFLAME") != nullptr ? std::getenv("BLASIUS_AOCL_LIBFLAME") : PP_AOCL_LIBFLAME;
    for (const auto& [what, path] : {
             std::pair{"libmkl_rt",     mkl_path },
             std::pair{"AOCL libflame", aocl_path}
    }) {
        if (path.empty() || access(path.c_str(), R_OK) != 0) {
            std::printf("%s not found at '%s'\n", what, path.c_str());
            return false;
        }
    }
    mkl = blasius::test::presetConfig("mkl", LP64, mkl_path);
    // By path, with the facts the preset states (libflame, plain names, the Aocl thread-control family).
    aocl = cfg::ProviderConfig{.lib_path = aocl_path, .index_width = LP64};
    aocl.provider = "aocl";
    aocl.thread_control = presets::ThreadControl::Aocl;
    aocl.openmp_family = presets::OpenMpFamily::Llvm;
    return true;
}

/**
 * @brief AOCL (its bundled libomp) Active and started, then a Swap to MKL INTEL (libiomp5, mapped
 *        at MKL's prime call): refused, AOCL keeps serving, no OMP: Error #15. Also under
 *        KMP_DUPLICATE_LIB_OK=True (a second CTest entry).
 */
int ompRealAoclThenMkl() {
    cfg::ProviderConfig mkl;
    cfg::ProviderConfig aocl;
    if (!realLibraries(mkl, aocl)) { return kSkip; }
    swapOk(aocl);
    if (!bigDgemmOk()) { fail("AOCL dgemm"); }
    const auto st = toStatus(DispatchTable::instance().swap(mkl));
    if (!g_with) {
        if (st != Status::Ok) { fail("swap without the check"); }
        return bigDgemmOk() ? kCorrect : kWrong; // MKL's libiomp5 starts beside AOCL's libomp: Error #15
    }
    check(st == Status::RefusedOpenMpFamily, std::string{"refused with its own status, got "} + to_string(st));
    const auto info = DispatchTable::instance().slotInfo(LP64);
    check(info.library_path == aocl.lib_path, "AOCL still Active");
    check(info.last_failure.find("libiomp5") != std::string::npos && info.last_failure.find("libomp") != std::string::npos,
          "introspection names both runtime objects: " + info.last_failure);
    std::printf("refusal: %s\n", info.last_failure.c_str());
    return bigDgemmOk() ? kCorrect : kWrong;
}

/**
 * @brief MKL INTEL first (libiomp5, started), then AOCL, whose `__kmpc_*` bind to libiomp5:
 *        accepted, introspection names libiomp5 as AOCL's serving runtime, and AOCL runs on it.
 */
int ompRealMklThenAocl() {
    cfg::ProviderConfig mkl;
    cfg::ProviderConfig aocl;
    if (!realLibraries(mkl, aocl)) { return kSkip; }
    swapOk(mkl);
    if (!bigDgemmOk()) { fail("MKL dgemm"); }
    const auto before = DispatchTable::instance().slotInfo(LP64);
    check(before.serving_runtime.find("libiomp5") != std::string::npos, "MKL's serving runtime is libiomp5: " + before.serving_runtime);
    swapOk(aocl);
    const auto info = DispatchTable::instance().slotInfo(LP64);
    check(info.library_path == aocl.lib_path, "AOCL Active");
    check(info.serving_runtime.find("libiomp5") != std::string::npos, "AOCL's serving runtime is libiomp5: " + info.serving_runtime);
    std::printf("AOCL serving runtime: %s\n", info.serving_runtime.c_str());
    return bigDgemmOk() ? kCorrect : kWrong;
}

const std::map<std::string_view, int (*)()> kScenarios = {
    {"stub_capture",           &stubCapture         },
    {"cross_provider",         &crossProvider       },
    {"ctor_window",            &ctorWindow          },
    {"lazy_prime",             &lazyPrime           },
    {"same_names",             &sameNames           },
    {"armpl_mp_gnu",           &armplMpGnu          },
    {"armpl_mp_llvm",          &armplMpLlvm         },
    {"armpl_serial",           &armplSerial         },
    {"armpl_llvm_conflict",    &armplLlvmConflict   },
    {"armpl_fallback_refused", &armplFallbackRefused},
    {"armpl_fallback_open",    &armplFallbackOpen   },
    {"armpl_word",             &armplWord           },
    {"armpl_word_serial",      &armplWordSerial     },
    {"armpl_real",             &armplReal           },
    {"omp_two_runtimes",       &ompTwoRuntimes      },
    {"omp_aocl_then_mkl",      &ompAoclThenMkl      },
    {"omp_consumer_started",   &ompConsumerStarted  },
    {"omp_capture",            &ompCapture          },
    {"omp_gnu_beside",         &ompGnuBeside        },
    {"omp_idle_mapped",        &ompIdleMapped       },
    {"omp_real_aocl_then_mkl", &ompRealAoclThenMkl  },
    {"omp_real_mkl_then_aocl", &ompRealMklThenAocl  },
    {"named_refusal",          &namedRefusal        },
    {"loaded_wheel",           &loadedWheel         },
    {"loaded_consumer",        &loadedConsumer      },
    {"licence_silent",         &licenceSilent       },
    {"mkl_prepare",            &mklPrepare          },
};

} // namespace

int main(int argc, char** argv) {
    if (argc != 3 || kScenarios.count(argv[1]) == 0 || (std::strcmp(argv[2], "with") != 0 && std::strcmp(argv[2], "without") != 0)) {
        std::fprintf(stderr, "usage: %s <scenario> <with|without>\n", argv[0]);
        return 1;
    }
    const std::string_view scenario = argv[1];
    g_with = std::strcmp(argv[2], "with") == 0;
    std::fflush(nullptr);

    const pid_t pid = fork();
    if (pid < 0) { return 1; }
    if (pid == 0) {
        blasius_test_no_core_dumps();
        // `without` a rebind: the step runs but writes nothing. Every other
        // `without` drops a hook or a preset fact from the config.
        if (!g_with && (scenario == "stub_capture" || scenario == "cross_provider" || scenario.starts_with("loaded_"))) {
            detail::setRebindForTesting(false);
        }
        // `without` the OpenMP runtime check: the second runtime starts and aborts.
        if (!g_with && (scenario.starts_with("omp_") || scenario == "named_refusal" || scenario == "armpl_llvm_conflict")) {
            detail::setRuntimeCheckForTesting(false);
        }
        const int rc = kScenarios.at(scenario)();
        std::fflush(nullptr);
        _exit(rc);
    }

    int status = 0;
    if (waitpid(pid, &status, 0) != pid) { return 1; }
    const bool exited = WIFEXITED(status);
    const int code = exited ? WEXITSTATUS(status) : -1;
    const char* outcome = !exited ? "crashed"
        : code == kCorrect        ? "correct"
        : code == kWrong          ? "wrong result"
        : code == kSkip           ? "skipped"
                                  : "check failed";
    if (!exited) { std::printf("child killed by signal %d (%s)\n", WTERMSIG(status), strsignal(WTERMSIG(status))); }
    std::printf("%s %s: %s\n", argv[1], argv[2], outcome);

    if (code == kSkip) {
        const char* expect = std::getenv("BLASIUS_EXPECT_PROVIDER");
        return expect != nullptr && std::string_view{expect} == "mkl" ? 1 : 4;
    }
    if (g_with) { return exited && code == kCorrect ? 0 : 1; }
    // Without the hook the failure must show: a wrong result, a crash or an abort.
    return (!exited || code == kWrong) ? 0 : 1;
}
