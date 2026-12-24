// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_elf_rebind.cpp
 * @brief ELF targeted rebinding against fake providers.
 *
 * A global intruder defines every name the providers use internally; each
 * provider is opened RTLD_LOCAL, so its references bind to the intruder
 * (capture) until rebind() repoints them at the provider's own definitions.
 *
 * Each fixture set is rebound once per process (rebinding is one-way), so
 * the observations are taken once and shared by the test cases below.
 */

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <dlfcn.h>
#include <link.h>
#include <span>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "elf_rebind.hpp"
#include "test_support.hpp"

extern "C" {
void blasius_prototype_snapshot(void);
void blasius_prototype_rebind(void* handle, int* rebound_fn, int* rebound_data);
}

using namespace blasius::isolation;
namespace ts = blasius::isolation::test;

namespace {

/** @brief What the fake provider's entry points see. */
struct Observed {
    int kernel = 0, core = 0, weak_fn = 0, ifunc = 0;
    int data = 0, weak_data = 0;
    int table_fn0 = 0, table_fn1 = 0, table_data0 = 0, table_data1 = 0;
    int* tls = nullptr;
};

/** @brief Symbol @p name of @p handle as function type `F`; fails the case when absent. */
template <typename F>
F fn(void* handle, const char* name) {
    void* p = dlsym(handle, name);
    REQUIRE(p != nullptr);
    return reinterpret_cast<F>(p);
}

/** @brief Call every fake entry point of provider @p h and record which object answered each. */
Observed observe(void* h) {
    Observed o;
    o.kernel = fn<int (*)()>(h, "fake_call_kernel")();
    o.core = fn<int (*)()>(h, "fake_call_core")();
    o.weak_fn = fn<int (*)()>(h, "fake_call_weak")();
    o.ifunc = fn<int (*)()>(h, "fake_call_ifunc")();
    o.data = fn<int (*)()>(h, "fake_read_data")();
    o.weak_data = fn<int (*)()>(h, "fake_read_weak_data")();
    auto table = fn<int (*)(int)>(h, "fake_call_table");
    auto data_table = fn<int (*)(int)>(h, "fake_read_table");
    o.table_fn0 = table(0);
    o.table_fn1 = table(1);
    o.table_data0 = data_table(0);
    o.table_data1 = data_table(1);
    o.tls = fn<int* (*)()>(h, "fake_tls_address")();
    return o;
}

/**
 * @brief The owned set of @p h, a runtime load since @p before, pinned in @p pinned and copied out
 *        for the helpers that take a vector.
 */
std::vector<link_map*> owned_since(const LoadedObjects& before, void* h, OwnedObjects& pinned,
                                   std::span<const std::string_view> layers = {}) {
    REQUIRE(owned_objects(before, h, layers, pinned) == RebindStatus::Ok);
    return {pinned.objects().begin(), pinned.objects().end()};
}

/** @brief The file names of the objects in @p owned, in order. */
std::vector<std::string> file_names(std::span<link_map* const> owned) {
    std::vector<std::string> names;
    for (const link_map* m : owned) {
        const std::string path = m->l_name;
        names.push_back(path.substr(path.rfind('/') + 1));
    }
    return names;
}

/** @brief The file name of @p path. */
std::string file_name(const std::string& path) { return path.substr(path.rfind('/') + 1); }

/** @brief One rebinding of fake_provider, shared by the cases that inspect it. */
struct ProviderRun {
    void* handle = nullptr;
    OwnedObjects pinned;
    std::vector<link_map*> owned;
    Observed before, after;
    int* intruder_tls = nullptr;
    RebindResult result, recheck;
    std::vector<Rewrite> rewrites;
    ts::Range relro;
    std::string relro_perms_before, relro_perms_after;
};

/** @brief Open fake_provider under the intruder and rebind it, once per process. */
const ProviderRun& provider_run() {
    static const ProviderRun run = [] {
        ProviderRun r;
        void* intruder = ts::load_intruder();
        r.intruder_tls = reinterpret_cast<int* (*)()>(dlsym(intruder, "fake_intruder_tls_address"))();
        const LoadedObjects before = LoadedObjects::capture();
        r.handle = dlopen(FAKE_PROVIDER_MAIN, RTLD_NOW | RTLD_LOCAL);
        REQUIRE(r.handle != nullptr);
        r.owned = owned_since(before, r.handle, r.pinned);
        r.relro = ts::relro_of(r.owned.front());
        r.relro_perms_before = ts::maps_perms(r.relro.lo);
        r.before = observe(r.handle);
        r.result = rebind(r.owned, {.write = true, .record = &r.rewrites});
        r.relro_perms_after = ts::maps_perms(r.relro.lo);
        r.after = observe(r.handle);
        r.recheck = rebind(r.owned, {.write = false});
        return r;
    }();
    return run;
}

/** @brief Whether the run's rewrite set holds a slot for symbol @p name. */
bool rewrote(const ProviderRun& r, const char* name) {
    return std::ranges::any_of(r.rewrites, [name](const Rewrite& w) { return std::string{w.name} == name; });
}

} // namespace

TEST_CASE("owned set is the provider and its dependency, provider first", "[isolation][rebind]") {
    const ProviderRun& r = provider_run();
    REQUIRE(r.owned.size() == 2);
    REQUIRE(std::string{r.owned[0]->l_name} == FAKE_PROVIDER_MAIN);
    REQUIRE(std::string{r.owned[1]->l_name}.find("blasius_fake_core_main") != std::string::npos);
}

TEST_CASE("a captured provider calls its own definitions after rebinding", "[isolation][rebind]") {
    const ProviderRun& r = provider_run();
    REQUIRE(r.result.status == RebindStatus::Ok);
    // Captured by the global intruder under RTLD_LOCAL.
    CHECK(r.before.kernel == 2);
    CHECK(r.before.core == 2);
    CHECK(r.before.data == 2);
    CHECK(r.before.table_fn0 == 2);
    CHECK(r.before.table_data0 == 2);
    // Own definitions after rebinding: JUMP_SLOT, GLOB_DAT and ABS64 alike,
    // including a definition in another owned object (the core).
    CHECK(r.after.kernel == 1);
    CHECK(r.after.core == 3);
    CHECK(r.after.data == 1);
    CHECK(r.after.table_fn0 == 1);
    CHECK(r.after.table_data0 == 1);
}

TEST_CASE("weak owned definitions are rebound", "[isolation][rebind]") {
    const ProviderRun& r = provider_run();
    CHECK(r.before.weak_fn == 2);
    CHECK(r.before.weak_data == 2);
    CHECK(r.before.table_fn1 == 2);
    CHECK(r.before.table_data1 == 2);
    CHECK(r.after.weak_fn == 1);
    CHECK(r.after.weak_data == 1);
    CHECK(r.after.table_fn1 == 1);
    CHECK(r.after.table_data1 == 1);
    CHECK(rewrote(r, "fake_weak_fn"));
    CHECK(rewrote(r, "fake_weak_data"));
}

TEST_CASE("TLS references are never rebound", "[isolation][rebind]") {
    const ProviderRun& r = provider_run();
    // The provider's TLS reference bound to the intruder's variable and stays there.
    REQUIRE(r.before.tls == r.intruder_tls);
    CHECK(r.after.tls == r.intruder_tls);
    CHECK_FALSE(rewrote(r, "fake_tls"));
}

TEST_CASE("an IFUNC definition resolves through dlsym and is rebound", "[isolation][rebind]") {
    const ProviderRun& r = provider_run();
    CHECK(r.before.ifunc == 2);
    CHECK(r.after.ifunc == 1);
    auto it = std::ranges::find_if(r.rewrites, [](const Rewrite& w) { return std::string{w.name} == "fake_ifunc"; });
    REQUIRE(it != r.rewrites.end());
    CHECK(it->function);
    // The slot holds the resolver's choice, not the resolver itself.
    CHECK(it->new_value == reinterpret_cast<std::uintptr_t>(dlsym(r.handle, "fake_ifunc")));
}

TEST_CASE("RELRO is lifted for the writes and restored afterwards", "[isolation][rebind]") {
    const ProviderRun& r = provider_run();
    REQUIRE(r.relro.hi > r.relro.lo);
    // Some of the slots written live in RELRO (the GOT, under -z now).
    CHECK(std::ranges::any_of(r.rewrites, [&](const Rewrite& w) { return w.slot >= r.relro.lo && w.slot < r.relro.hi; }));
    CHECK(r.relro_perms_before.substr(0, 3) == "r--");
    CHECK(r.relro_perms_after.substr(0, 3) == "r--");
}

TEST_CASE("counts describe the walk, and a second pass finds nothing left", "[isolation][rebind]") {
    const ProviderRun& r = provider_run();
    const RebindCounts& c = r.result.counts;
    CHECK(c.objects == 2);
    // fake_kernel, fake_core_kernel, fake_weak_fn, fake_ifunc (JUMP_SLOT) and
    // fake_kernel, fake_weak_fn (ABS64).
    CHECK(c.rebound_functions == 6);
    // fake_data, fake_weak_data: GLOB_DAT and ABS64 each.
    CHECK(c.rebound_data == 4);
    CHECK(r.rewrites.size() == c.rebound_functions + c.rebound_data);
    CHECK(c.relocations >= c.outside);
    CHECK(c.outside >= c.rebound_functions + c.rebound_data);

    REQUIRE(r.recheck.status == RebindStatus::Ok);
    CHECK(r.recheck.counts.rebound_functions == 0);
    CHECK(r.recheck.counts.rebound_data == 0);
}

TEST_CASE("an unresolved lazy slot is resolved to the own definition", "[isolation][rebind]") {
    ts::load_intruder();
    const LoadedObjects before = LoadedObjects::capture();
    void* h = dlopen(FAKE_LAZY_MAIN, RTLD_LAZY | RTLD_LOCAL);
    REQUIRE(h != nullptr);
    OwnedObjects pinned;
    const std::vector<link_map*> owned = owned_since(before, h, pinned);
    REQUIRE(owned.size() == 1);
    const RebindResult res = rebind(owned);
    REQUIRE(res.status == RebindStatus::Ok);
    CHECK(res.counts.rebound_functions == 1);
    // Without rebinding, the first call would bind global-first to the intruder (2).
    CHECK(fn<int (*)()>(h, "fake_call_lazy")() == 1);
}

TEST_CASE("a definition under a hidden version only is skipped", "[isolation][rebind]") {
    ts::load_intruder();
    const LoadedObjects before = LoadedObjects::capture();
    void* h = dlopen(FAKE_VERSIONED_MAIN, RTLD_NOW | RTLD_LOCAL);
    REQUIRE(h != nullptr);
    OwnedObjects pinned;
    const std::vector<link_map*> owned = owned_since(before, h, pinned);
    const RebindResult res = rebind(owned);
    REQUIRE(res.status == RebindStatus::Ok);
    CHECK(res.counts.rebound_functions == 0);
    CHECK(res.counts.skipped == 1);
    CHECK(fn<int (*)()>(h, "fake_call_hidden")() == 2);
}

TEST_CASE("the rewrite set equals the prototype walker's", "[isolation][rebind][prototype]") {
    ts::load_intruder();
    // Both snapshots before the oracle set loads; each walker then rewrites a
    // forked copy of the same process, and the changed words are compared.
    blasius_prototype_snapshot();
    const LoadedObjects before = LoadedObjects::capture();
    void* h = dlopen(FAKE_PROVIDER_ORACLE, RTLD_NOW | RTLD_LOCAL);
    REQUIRE(h != nullptr);
    REQUIRE(dlopen(FAKE_LAZY_ORACLE, RTLD_LAZY | RTLD_LOCAL) != nullptr);
    REQUIRE(dlopen(FAKE_VERSIONED_ORACLE, RTLD_NOW | RTLD_LOCAL) != nullptr);
    OwnedObjects pinned;
    const std::vector<link_map*> owned = owned_since(before, h, pinned);
    REQUIRE(owned.size() == 4);

    const ts::ChildDiff proto = ts::diff_in_child(owned, [&] {
        int fn_count = 0;
        int data_count = 0;
        blasius_prototype_rebind(h, &fn_count, &data_count);
        return true;
    });
    const ts::ChildDiff module = ts::diff_in_child(owned, [&] {
        std::vector<Rewrite> rec;
        const RebindResult res = rebind(owned, {.write = true, .record = &rec});
        if (res.status != RebindStatus::Ok) { return false; }
        // The record must describe exactly what was written.
        std::vector<ts::Word> recorded;
        recorded.reserve(rec.size());
        for (const Rewrite& w : rec) {
            recorded.emplace_back(w.slot, w.new_value);
        }
        std::ranges::sort(recorded);
        return recorded == ts::diff_now();
    });
    REQUIRE(proto.ok);
    REQUIRE(module.ok);
    // provider: 10 slots (see the counts test), lazy: 1.
    CHECK(module.words.size() == 11);
    CHECK(module.words == proto.words);
}

TEST_CASE("bad input returns a status", "[isolation][rebind]") {
    OwnedObjects owned;
    CHECK(owned_objects(LoadedObjects::capture(), nullptr, {}, owned) == RebindStatus::InvalidObject);
    CHECK(owned.empty());
    CHECK(dependency_objects(nullptr, {}, owned) == RebindStatus::InvalidObject);
    CHECK(owned.empty());
    link_map* null_map = nullptr;
    CHECK(rebind(std::span<link_map* const>{&null_map, 1}).status == RebindStatus::InvalidObject);
    const RebindResult empty = rebind({});
    CHECK(empty.status == RebindStatus::Ok);
    CHECK(empty.counts.objects == 0);
    CHECK(std::string{to_string(RebindStatus::ProtectFailed)} == "could not make RELRO writable");
}

TEST_CASE("objects already loaded are not owned", "[isolation][rebind]") {
    void* h = ts::load_intruder();
    OwnedObjects owned;
    REQUIRE(owned_objects(LoadedObjects::capture(), h, {}, owned) == RebindStatus::Ok);
    CHECK(owned.empty());
}

namespace {

/** @brief Skip a case whose fixtures an earlier case in this process already loaded: the snapshot would hold them. */
void require_fresh_owned_set() {
    for (const char* path : {FAKE_PROVIDER_OWNED, FAKE_BYSTANDER_HERE, FAKE_BYSTANDER_ELSEWHERE}) {
        if (dlopen(path, RTLD_LAZY | RTLD_NOLOAD) != nullptr) { SKIP("'" << path << "' is already loaded in this process"); }
    }
}

/**
 * @brief A Consumer's libraries loaded between the snapshot and the provider's open, as another
 *        thread's dlopen would be: one outside the provider's directory, one
 *        inside it.
 */
struct Window {
    LoadedObjects before;
    void* elsewhere = nullptr;
    void* here = nullptr;
    void* provider = nullptr;
};

Window open_in_window() {
    Window w;
    w.before = LoadedObjects::capture();
    w.elsewhere = dlopen(FAKE_BYSTANDER_ELSEWHERE, RTLD_NOW | RTLD_LOCAL);
    w.here = dlopen(FAKE_BYSTANDER_HERE, RTLD_NOW | RTLD_LOCAL);
    w.provider = dlopen(FAKE_PROVIDER_OWNED, RTLD_NOW | RTLD_LOCAL);
    REQUIRE(w.elsewhere != nullptr);
    REQUIRE(w.here != nullptr);
    REQUIRE(w.provider != nullptr);
    return w;
}

} // namespace

TEST_CASE("a library loaded meanwhile outside the provider's directory is not owned", "[isolation][owned]") {
    require_fresh_owned_set();
    const Window w = open_in_window();
    OwnedObjects pinned;
    REQUIRE(owned_objects(w.before, w.provider, {}, pinned) == RebindStatus::Ok);
    const auto names = file_names(pinned.objects());
    // The provider, its DT_NEEDED closure, and (no preset layers: B2) the new object beside it.
    CHECK(names ==
          std::vector<std::string>{file_name(FAKE_PROVIDER_OWNED), "libblasius_fake_core_owned.so", file_name(FAKE_BYSTANDER_HERE)});
    CHECK(std::ranges::find(names, file_name(FAKE_BYSTANDER_ELSEWHERE)) == names.end());
}

TEST_CASE("with the preset's layer names, only named layers join the closure", "[isolation][owned]") {
    require_fresh_owned_set();
    const Window w = open_in_window();
    OwnedObjects none_named;
    const std::string_view no_match[] = {"libmkl_core.so*"};
    REQUIRE(owned_objects(w.before, w.provider, no_match, none_named) == RebindStatus::Ok);
    CHECK(file_names(none_named.objects()) == std::vector<std::string>{file_name(FAKE_PROVIDER_OWNED), "libblasius_fake_core_owned.so"});

    // A named layer is owned wherever it lives.
    OwnedObjects named;
    const std::string_view bystanders[] = {"libblasius_fake_bystander_*.so"};
    REQUIRE(owned_objects(w.before, w.provider, bystanders, named) == RebindStatus::Ok);
    CHECK(file_names(named.objects()) ==
          std::vector<std::string>{file_name(FAKE_PROVIDER_OWNED), "libblasius_fake_core_owned.so", file_name(FAKE_BYSTANDER_ELSEWHERE),
                                   file_name(FAKE_BYSTANDER_HERE)});
}

TEST_CASE("an adopted provider owns its closure and its named layers only", "[isolation][owned]") {
    require_fresh_owned_set();
    const Window w = open_in_window();
    OwnedObjects closure;
    REQUIRE(dependency_objects(w.provider, {}, closure) == RebindStatus::Ok);
    CHECK(file_names(closure.objects()) == std::vector<std::string>{file_name(FAKE_PROVIDER_OWNED), "libblasius_fake_core_owned.so"});
    OwnedObjects with_layer;
    const std::string_view here[] = {"libblasius_fake_bystander_here.so"};
    REQUIRE(dependency_objects(w.provider, here, with_layer) == RebindStatus::Ok);
    CHECK(file_names(with_layer.objects()) ==
          std::vector<std::string>{file_name(FAKE_PROVIDER_OWNED), "libblasius_fake_core_owned.so", file_name(FAKE_BYSTANDER_HERE)});
}

TEST_CASE("a library loaded and unloaded meanwhile is not owned, and owned objects stay pinned", "[isolation][owned]") {
    require_fresh_owned_set();
    const LoadedObjects before = LoadedObjects::capture();
    void* gone = dlopen(FAKE_BYSTANDER_HERE, RTLD_NOW | RTLD_LOCAL);
    REQUIRE(gone != nullptr);
    REQUIRE(dlclose(gone) == 0);
    void* provider = dlopen(FAKE_PROVIDER_OWNED, RTLD_NOW | RTLD_LOCAL);
    REQUIRE(provider != nullptr);
    {
        OwnedObjects pinned;
        REQUIRE(owned_objects(before, provider, {}, pinned) == RebindStatus::Ok);
        CHECK(pinned.size() == 2);
    }
    // The handles are closed with the set, and RTLD_NODELETE keeps the objects it pinned mapped,
    // since rebinding may point the provider's slots into them: closing the provider (which
    // BLASius itself opens RTLD_NODELETE) leaves its dependency loaded.
    const std::string provider_path = FAKE_PROVIDER_OWNED;
    const std::string core = provider_path.substr(0, provider_path.rfind('/') + 1) + "libblasius_fake_core_owned.so";
    REQUIRE(dlclose(provider) == 0);
    CHECK(dlopen(core.c_str(), RTLD_LAZY | RTLD_NOLOAD) != nullptr);
    CHECK(dlopen(FAKE_BYSTANDER_HERE, RTLD_LAZY | RTLD_NOLOAD) == nullptr);
}
