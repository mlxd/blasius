// SPDX-License-Identifier: Apache-2.0
/**
 * @file programmatic_provider.cpp
 * @brief Example 2 — driving provider selection from code, with the C++ wrapper.
 *
 * The environment configures providers without touching code (example 1).
 * When a program needs both widths pinned, or chooses a provider from
 * something it discovers at run time, it makes an Application override in
 * code. This example pins a provider into each dense Slot through the
 * header-only C++ wrapper (<blasius/blasius.hpp>), then shows what BLASius
 * reports about them and that the ordinary CBLAS surface routes to them.
 *
 *   programmatic_provider [LP64-SPEC] [ILP64-SPEC]
 *
 * where SPEC is provider spec text, e.g.
 *   .../scipy.libs/libscipy_openblas-5f890258.so,prefix=scipy_
 *   .../numpy.libs/libscipy_openblas64_-017048f4.so,prefix=scipy_,suffix=64_
 *   mkl,threading=serial
 *
 * A width with no SPEC keeps the Default search (the Shipped baseline). The
 * wrapper calls only libblasius's exported C functions, so this program links
 * BLASius::blasius and nothing else, as any installed Consumer would.
 */
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

#include <blasius/blasius.hpp>

namespace {

const char* to_text(blasius::thread_control kind) {
    switch (kind) {
        case blasius::thread_control::openblas: return "openblas_set_num_threads";
        case blasius::thread_control::mkl: return "MKL_Set_Num_Threads";
        case blasius::thread_control::openmp: return "omp_set_num_threads";
        case blasius::thread_control::aocl: return "bli_thread_set_num_threads";
        case blasius::thread_control::accelerate: return "BLASSetThreading";
        case blasius::thread_control::none: return "none (sequential or uncontrollable)";
        case blasius::thread_control::unknown: break;
    }
    return "unknown (no provider loaded)";
}

const char* to_text(blasius::source s) {
    switch (s) {
        case blasius::source::application: return "application override";
        case blasius::source::env: return "environment";
        case blasius::source::file: return "config file";
        case blasius::source::consumer_default: return "consumer default";
        case blasius::source::default_search: return "default search";
        case blasius::source::auto_: return "auto";
    }
    return "?";
}

/** @brief Parse SPEC text and make it the Application override of `slot`. */
bool pin(blasius::slot slot, std::string_view text, const char* label) {
    std::array<char, 1024> storage{};
    const auto spec = blasius::provider_spec::parse(text, storage);
    if (!spec) {
        std::printf("%-6s '%.*s' is not a provider spec: %s\n", label, static_cast<int>(text.size()), text.data(),
                    blasius::status_string(spec.error()).data());
        return false;
    }
    const auto set = blasius::set_provider(slot, *spec);
    std::printf("%-6s %.*s -> %s\n", label, static_cast<int>(text.size()), text.data(),
                blasius::status_string(set ? *set : set.error()).data());
    return set.has_value();
}

} // namespace

int main(int argc, char** argv) {
    int failures = 0;

    std::puts("== provider selection ==");
    if (argc > 1) { failures += pin(blasius::dense_lp64, argv[1], "LP64") ? 0 : 1; }
    if (argc > 2) { failures += pin(blasius::dense_ilp64, argv[2], "ILP64") ? 0 : 1; }
    if (argc <= 2) { std::puts("(a width with no spec keeps the Default search)"); }

    // Open both Slots now rather than at their first call. load_all opens only
    // configured Slots; a spec lookup resolves any Slot as a call would.
    if (const auto loaded = blasius::load_all()) {
        for (const auto& e : *loaded) {
            std::printf("load_all: slot %d -> %s\n", static_cast<int>(e.slot), blasius::status_string(e.status).data());
        }
    }
    using ddot_t = double(int, const double*, int, const double*, int);
    const auto ddot = blasius::lookup<ddot_t>("cblas_ddot", blasius::width::lp64);
    (void)blasius::lookup("cblas_ddot", blasius::width::ilp64);

    std::puts("\n== what BLASius reports (detected at load, not declared) ==");
    for (const auto [slot, label] : {
             std::pair{blasius::dense_lp64,  "LP64" },
             std::pair{blasius::dense_ilp64, "ILP64"}
    }) {
        const auto info = blasius::get_slot_info(slot);
        if (!info || !info->active) {
            std::printf("%-6s no provider\n", label);
            continue;
        }
        const auto why = blasius::explain(blasius::field::provider, slot);
        std::printf("%-6s %s (prefix '%s', suffix '%s'), from the %s\n", label, info->provider_name.value_or("?").c_str(),
                    info->prefix.value_or("").c_str(), info->suffix.value_or("").c_str(), why ? to_text(why->source) : "?");
        std::printf("       thread control: %s\n", to_text(info->thread_control));
    }

    std::puts("\n== thread control ==");
    const auto threads = blasius::set_num_threads(2);
    std::printf("set_num_threads(2) -> %s; get_num_threads() = %d\n", blasius::status_string(threads ? *threads : threads.error()).data(),
                blasius::get_num_threads());

    std::puts("\n== dispatched calls ==");
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};

    // (a) Typed access through a lookup: no dispatch on the call. The pointer
    //     is pinned to the provider Active now; it does not follow a Swap.
    if (ddot) {
        const double d = (*ddot)(3, x, 1, y, 1);
        std::printf("lookup<ddot_t>(\"cblas_ddot\") = %g\n", d);
        failures += std::fabs(d - 32.0) < 1e-12 ? 0 : 1;
    } else {
        std::printf("lookup(\"cblas_ddot\") -> %s\n", blasius::status_string(ddot.error()).data());
        ++failures;
    }

    // (b) The ordinary public surface, routed to the providers pinned above.
    const double d32 = cblas_ddot(3, x, 1, y, 1);
    std::printf("cblas_ddot()                  = %g\n", d32);
    failures += std::fabs(d32 - 32.0) < 1e-12 ? 0 : 1;
    if (const auto info = blasius::get_slot_info(blasius::dense_ilp64); info && info->active) {
        const double d64 = cblas_ddot_64(3, x, 1, y, 1);
        std::printf("cblas_ddot_64()               = %g\n", d64);
        failures += std::fabs(d64 - 32.0) < 1e-12 ? 0 : 1;
    }

    std::printf("\n%s\n", failures == 0 ? "all checks passed" : "FAILED");
    return failures == 0 ? 0 : 1;
}
