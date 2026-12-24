// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_mkl_rebind.cpp
 * @brief Opt-in local benchmark: rebinding a primed libmkl_rt, with every CBLAS and LAPACKE stub
 *        name in global scope, against the 50 ms whole-prepare gate (ADR 0001),
 *        plus the rewrite set against the prototype's.
 *
 * libmkl_rt comes from BLASIUS_MKL_RT, else the BLASIUS_TEST_MKL_RT cache
 * path. Absent, the tests skip; BLASIUS_EXPECT_PROVIDER=mkl makes that a failure.
 */
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg): the test prints its own failures and report with printf
// NOLINTBEGIN(concurrency-mt-unsafe): the test sets and reads the process environment on the Catch2 thread, before the code under test reads it

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <dlfcn.h>
#include <fnmatch.h>
#include <link.h>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

#include "elf_rebind.hpp"
#include "provider_presets.hpp"
#include "test_support.hpp"

extern "C" {
void blasius_prototype_snapshot(void);
void blasius_prototype_rebind(void* handle, int* rebound_fn, int* rebound_data);
}

using namespace blasius::isolation;
namespace ts = blasius::isolation::test;

namespace {

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr bool kSanitized = true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif
#else
constexpr bool kSanitized = false;
#endif

/** @brief CPU time of this thread in ms: unlike wall time, it leaves out what other processes ran meanwhile. */
double cpu_ms() {
    timespec t{};
    REQUIRE(clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) == 0);
    return (static_cast<double>(t.tv_sec) * 1e3) + (static_cast<double>(t.tv_nsec) * 1e-6);
}

/** @brief Symbol @p name of @p h as function type `F`; fails the case when absent. */
template <typename F>
F sym(void* h, const char* name) {
    void* p = dlsym(h, name);
    REQUIRE(p != nullptr);
    return reinterpret_cast<F>(p);
}

/** @brief The libmkl_rt to test, or a skip (a failure under BLASIUS_EXPECT_PROVIDER=mkl). */
std::string mkl_path_or_skip() {
    const char* env = std::getenv("BLASIUS_MKL_RT");
    const std::string path = (env != nullptr) && ((*env) != 0) ? env : BLASIUS_TEST_MKL_RT;
    const char* expect = std::getenv("BLASIUS_EXPECT_PROVIDER");
    const bool required = (expect != nullptr) && std::string{expect} == "mkl";
    if (path.empty() || access(path.c_str(), R_OK) != 0) {
        if (required) { FAIL("BLASIUS_EXPECT_PROVIDER=mkl but libmkl_rt is not readable at '" << path << "'"); }
        SKIP("libmkl_rt not found at '" << path << "'; set BLASIUS_MKL_RT to run");
    }
    // Each case needs a fresh load; ctest runs each case in its own process.
    if (dlopen(path.c_str(), RTLD_LAZY | RTLD_NOLOAD) != nullptr) { SKIP("libmkl_rt already loaded in this process"); }
    // BLASius's plain names in global scope: a captured internal call exits 42.
    REQUIRE(dlopen(FAKE_STUBS, RTLD_NOW | RTLD_GLOBAL) != nullptr);
    return path;
}

/** @brief The MKL preset's layer file names (presets/providers.toml), as Swap prepare passes them. */
std::span<const std::string_view> mkl_layers() {
    const auto* facts = blasius::presets::find_facts(blasius::presets::Provider::Mkl, blasius::presets::Platform::LinuxX8664);
    REQUIRE(facts != nullptr);
    REQUIRE(!facts->layers.empty());
    return facts->layers;
}

/** @brief The owned set of primed @p mkl, a runtime load since @p before, pinned in @p pinned and copied out. */
std::vector<link_map*> owned_since(const LoadedObjects& before, void* mkl, OwnedObjects& pinned) {
    REQUIRE(owned_objects(before, mkl, mkl_layers(), pinned) == RebindStatus::Ok);
    return {pinned.objects().begin(), pinned.objects().end()};
}

/** @brief What new_named_layers() collects: loaded objects absent from `before` whose file name is a layer name. */
struct LayerScan {
    const LoadedObjects* before;
    std::span<const std::string_view> layers;
    std::set<std::string> found;
};

/** @brief Every loaded object new since @p before whose file name matches one of @p layers. */
std::set<std::string> new_named_layers(const LoadedObjects& before, std::span<const std::string_view> layers) {
    LayerScan scan{.before = &before, .layers = layers, .found = {}};
    dl_iterate_phdr(
        [](dl_phdr_info* info, std::size_t, void* data) {
            auto* s = static_cast<LayerScan*>(data);
            const std::string path = info->dlpi_name != nullptr ? info->dlpi_name : "";
            const std::string file = path.substr(path.rfind('/') + 1);
            if (s->before->contains(info->dlpi_addr)) { return 0; }
            for (const std::string_view layer : s->layers) {
                if (fnmatch(std::string{layer}.c_str(), file.c_str(), 0) == 0) { s->found.insert(path); }
            }
            return 0;
        },
        &scan);
    return scan.found;
}

using ddot_t = double (*)(int, const double*, int, const double*, int);
const double kX[3] = {1, 2, 3}, kY[3] = {4, 5, 6};

/**
 * @brief Opens libmkl_rt RTLD_LOCAL and primes it: one minimal call loads the layers MKL opens
 *        itself, so they are owned when rebinding runs.
 */
void* open_primed(const std::string& path) {
    void* mkl = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    REQUIRE(mkl != nullptr);
    REQUIRE(sym<ddot_t>(mkl, "cblas_ddot")(3, kX, 1, kY, 1) == 32.0);
    return mkl;
}

} // namespace

TEST_CASE("rebinding primed libmkl_rt stays well under the prepare gate", "[isolation][mkl][benchmark]") {
    const std::string path = mkl_path_or_skip();
    const double t0 = cpu_ms();
    const LoadedObjects before = LoadedObjects::capture();
    void* mkl = open_primed(path);
    const double t1 = cpu_ms();

    OwnedObjects pinned;
    const std::vector<link_map*> owned = owned_since(before, mkl, pinned);
    const RebindResult res = rebind(owned);
    const double rebind_ms = cpu_ms() - t1;
    const double prepare_ms = cpu_ms() - t0;
    REQUIRE(res.status == RebindStatus::Ok);

    std::printf("mkl: %zu objects, %zu relocations, %zu outside, rebound %zu fn + %zu data, %zu skipped\n"
                "mkl: CPU time: rebind %.2f ms, prepare (dlopen + prime + rebind) %.2f ms%s\n",
                res.counts.objects, res.counts.relocations, res.counts.outside, res.counts.rebound_functions, res.counts.rebound_data,
                res.counts.skipped, rebind_ms, prepare_ms, kSanitized ? " [sanitized: gate not asserted]" : "");
    CHECK(res.counts.objects >= 2);
    CHECK(res.counts.rebound_functions > 0);

    // Nothing left to rebind, and the provider still computes without
    // landing on a global stub.
    const RebindResult again = rebind(owned, {.write = false});
    REQUIRE(again.status == RebindStatus::Ok);
    CHECK(again.counts.rebound_functions + again.counts.rebound_data == 0);
    CHECK(sym<ddot_t>(mkl, "cblas_ddot")(3, kX, 1, kY, 1) == 32.0);
    using dgesv_t = int (*)(int, int, int, double*, int, int*, double*, int);
    double a[4] = {2, 1, 1, 3};
    double b[2] = {3, 5};
    int ipiv[2] = {};
    REQUIRE(sym<dgesv_t>(mkl, "LAPACKE_dgesv")(101 /* row major */, 2, 1, a, 2, ipiv, b, 1) == 0);
    CHECK(b[0] > 0.79);
    CHECK(b[0] < 0.81);

    if (!kSanitized) {
        CHECK(prepare_ms < 50.0);
        CHECK(rebind_ms < 25.0); // "well under": at most half the whole-prepare gate
    }
}

TEST_CASE("primed libmkl_rt owns exactly its closure and the preset's layers", "[isolation][mkl][owned]") {
    const std::string path = mkl_path_or_skip();
    const LoadedObjects before = LoadedObjects::capture();
    void* mkl = open_primed(path);
    OwnedObjects pinned;
    REQUIRE(owned_objects(before, mkl, mkl_layers(), pinned) == RebindStatus::Ok);
    std::vector<std::string> got;
    for (const link_map* m : pinned.objects()) {
        got.emplace_back(m->l_name);
    }
    // libmkl_rt first; its DT_NEEDED closure is the shared runtime (libc, libdl, ...), never owned.
    link_map* self = nullptr;
    REQUIRE(dlinfo(mkl, RTLD_DI_LINKMAP, static_cast<void*>(&self)) == 0);
    REQUIRE(!got.empty());
    CHECK(got.front() == self->l_name);
    std::set<std::string> want = new_named_layers(before, mkl_layers());
    want.insert(self->l_name);
    CHECK(std::set<std::string>(got.begin(), got.end()) == want);
    CHECK(got.size() == want.size());
    const auto has = [&](const char* stem) {
        return std::ranges::any_of(got, [stem](const std::string& p) { return p.find(stem) != std::string::npos; });
    };
    CHECK(has("/libmkl_core.so")); // and at least one threading and one interface layer
    CHECK((has("/libmkl_intel_thread.so") || has("/libmkl_gnu_thread.so") || has("/libmkl_sequential.so") || has("/libmkl_tbb_thread.so")));
    CHECK((has("/libmkl_intel_lp64.so") || has("/libmkl_intel_ilp64.so") || has("/libmkl_gf_lp64.so") || has("/libmkl_gf_ilp64.so")));
    for (const std::string& p : got) {
        std::printf("mkl owned: %s\n", p.c_str());
    }
}

TEST_CASE("rewrite set on primed libmkl_rt equals the prototype walker's", "[isolation][mkl][prototype]") {
    const std::string path = mkl_path_or_skip();
    blasius_prototype_snapshot();
    const LoadedObjects before = LoadedObjects::capture();
    void* mkl = open_primed(path);
    OwnedObjects pinned;
    const std::vector<link_map*> owned = owned_since(before, mkl, pinned);

    const ts::ChildDiff proto = ts::diff_in_child(owned, [&] {
        int fn_count = 0;
        int data_count = 0;
        blasius_prototype_rebind(mkl, &fn_count, &data_count);
        return true;
    });
    const ts::ChildDiff module = ts::diff_in_child(owned, [&] { return rebind(owned).status == RebindStatus::Ok; });
    REQUIRE(proto.ok);
    REQUIRE(module.ok);
    std::printf("mkl: %zu words rewritten by the module, %zu by the prototype\n", module.words.size(), proto.words.size());
    CHECK(!module.words.empty());
    CHECK(module.words == proto.words);
}
// NOLINTEND(concurrency-mt-unsafe)
// NOLINTEND(cppcoreguidelines-pro-type-vararg)
