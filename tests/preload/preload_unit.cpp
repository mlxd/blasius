// SPDX-License-Identifier: Apache-2.0
/**
 * @file preload_unit.cpp
 * @brief The `preload` source's internal behaviour, through
 *        the library objects: the rebinding rule and the source that was not
 *        compiled in.
 *
 * Usage: blasius_preload_unit <scenario> <fixture A>
 *
 *   rebind_with         LD_PRELOAD holds an unprefixed provider (pp_p32);
 *                       a second unprefixed provider (pp_q32) loaded by
 *                       path is rebound and answers 2003
 *   rebind_without      the same with rebinding off: the preload
 *                       captures its kernel and the answer is 1003
 *   rebind_unavailable  rebinding answers "unsupported": refused while
 *                       the unprefixed provider is preloaded, loaded
 *                       when nothing is preloaded
 *   prime_first         pp_q32 with a preset prime hook: primed, then
 *                       rebound
 *   uncompiled          a build with `named` only, asked for `global`:
 *                       a Warning naming BLASIUS_PRELOAD_SOURCES, and
 *                       a Slot selecting the source falls back
 *
 * Exit codes: 0 pass, 1 fail.
 */
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>

#include "dispatch_table.hpp"
#include "preload_source.hpp"
#include "provider_isolation.hpp"

using namespace blasius;
namespace cfg = blasius::config;

namespace {

constexpr auto LP64 = cfg::IndexWidth::LP64;

int g_failures = 0;

void check(bool cond, const std::string& what) {
    if (!cond) {
        std::fprintf(stderr, "CHECK FAILED: %s\n", what.c_str());
        ++g_failures;
    }
}

/** @brief A private table over a fake environment. */
struct Fixture {
    std::map<std::string, std::string> env;

    cfg::resolver_options options() {
        cfg::resolver_options o;
        o.getenv_fn = [this](const char* name) -> const char* {
            const auto it = env.find(name);
            return it == env.end() ? nullptr : it->second.c_str();
        };
        o.read_file = [](const std::string&, std::string&) { return false; };
        o.library_dir = [] { return std::string{}; };
        return o;
    }
};

double ddot(DispatchTable& t) {
    const auto l = t.lookup("cblas_ddot", LP64);
    if (!l.found()) { return -1.0; }
    const double one = 1.0;
    return l.as<double(int, const double*, int, const double*, int)>()(3, &one, 1, &one, 1);
}

cfg::ProviderConfig byPath(const char* path) { return {.lib_path = path, .index_width = LP64}; }

/** @brief A second unprefixed provider loaded by path while pp_p32 is preloaded. */
int rebind(std::string_view variant) {
    const bool preloaded = detail::unprefixedProviderPreloaded();
    std::printf("unprefixed provider preloaded: %s\n", preloaded ? "yes" : "no");
    Fixture f;
    DispatchTable t{f.options()};
    if (variant == "with") {
        check(preloaded, "LD_PRELOAD holds an unprefixed provider");
        check(t.swap(byPath(PP_Q32)).has_value(), "swap to pp_q32");
        const auto info = t.slotInfo(LP64);
        check(info.isolation.rebound && info.isolation.rebound_slots > 0, "rebinding repointed pp_q32's captured kernel");
        const double got = ddot(t);
        std::printf("result %.0f, want 2003\n", got);
        check(got == 2003.0, "pp_q32 runs its own kernel");
    } else if (variant == "without") {
        detail::setRebindForTesting(false);
        check(t.swap(byPath(PP_Q32)).has_value(), "swap to pp_q32");
        const double got = ddot(t);
        std::printf("result %.0f (the preload's kernel: 1003)\n", got);
        check(got == 1003.0, "without rebinding the preload captures pp_q32's kernel");
    } else if (variant == "unavailable") {
        detail::setRebindUnsupportedForTesting(true);
        const auto st = toStatus(t.swap(byPath(PP_Q32)));
        const auto info = t.slotInfo(LP64);
        std::printf("swap: %s; %s\n", to_string(st), info.last_failure.c_str());
        if (preloaded) {
            check(st == Status::IsolationFailed, "refused where rebinding is unavailable");
            check(info.last_failure.find("unprefixed provider is preloaded") != std::string::npos, "the refusal says why");
            check(!info.active, "nothing published");
        } else {
            check(st == Status::Ok, "nothing preloaded: nothing to refuse");
        }
    } else {
        return 2;
    }
    return g_failures == 0 ? 0 : 1;
}

/** @brief The prime hook runs before rebinding, as for any provider with a preset. */
int primeFirst() {
    check(detail::unprefixedProviderPreloaded(), "LD_PRELOAD holds an unprefixed provider");
    Fixture f;
    DispatchTable t{f.options()};
    const auto steps = t.prepareSteps();
    const auto at = [&](std::string_view s) { return std::ranges::find(steps, s) - steps.begin(); };
    check(at("prime") < at("rebind"), "prime comes before rebind in prepare");
    auto c = byPath(PP_Q32);
    c.prime = presets::PrimeHook::CblasDdotN1;
    check(t.swap(c).has_value(), "swap to pp_q32 with a prime hook");
    const auto info = t.slotInfo(LP64);
    check(info.isolation.primed && info.isolation.rebound, "primed and rebound");
    check(ddot(t) == 2003.0, "pp_q32 runs its own kernel");
    return g_failures == 0 ? 0 : 1;
}

/** @brief A source asked for at run time that the build did not compile in. */
int uncompiled(const std::string& fixture_a) {
    detail::setCompiledPreloadSourcesForTesting(static_cast<int>(cfg::preload_named));
    check(!detail::uncompiledPreloadNote(cfg::preload_global).empty(), "global is not compiled in");
    check(detail::uncompiledPreloadNote(cfg::preload_named).empty(), "named is");

    Fixture f;
    f.env["BLASIUS_PRELOAD"] = "global";
    f.env["BLASIUS_DENSE_LP64_PROVIDER"] = "preload";
    f.env["BLASIUS_DENSE_LP64_BASELINE"] = fixture_a + ",prefix=fx_";
    DispatchTable t{f.options()};

    std::ostringstream captured;
    auto* old = std::cerr.rdbuf(captured.rdbuf());
    const auto st = toStatus(t.ensureProvider(LP64));
    std::cerr.rdbuf(old);
    const auto text = captured.str();
    std::fprintf(stderr, "---- captured log\n%s---- end\n", text.c_str());

    check(st == Status::Ok, "the Slot has a provider");
    check(text.find("blasius[warning]: preload = global asks for the 'global' source, which this build did not compile in") !=
              std::string::npos,
          "a Warning says the source is not compiled in");
    check(text.find("BLASIUS_PRELOAD_SOURCES") != std::string::npos, "the Warning names BLASIUS_PRELOAD_SOURCES");
    const auto info = t.slotInfo(LP64);
    check(info.active && info.binding_mode != BindingMode::Preload && info.library_path == fixture_a, "the Slot fell back to fixture A");
    check(info.last_failure_status == Status::InvalidConfig && info.last_failure.find("BLASIUS_PRELOAD_SOURCES") != std::string::npos,
          "the Slot's failure names BLASIUS_PRELOAD_SOURCES");
    return g_failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: %s <scenario> <fixture A>\n", argv[0]);
        return 2;
    }
    const std::string_view scenario = argv[1];
    int rc = 2;
    if (scenario.starts_with("rebind_")) { rc = rebind(scenario.substr(7)); }
    if (scenario == "prime_first") { rc = primeFirst(); }
    if (scenario == "uncompiled") { rc = uncompiled(argv[2]); }
    std::printf("%s\n", rc == 0 ? "ok" : "FAILED");
    return rc;
}
