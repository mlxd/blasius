// SPDX-License-Identifier: Apache-2.0
/**
 * @file shipped_baseline_build.cpp
 * @brief The run-time view of the Shipped baseline's threading variant: the
 *        provider facts that depend on how this build's baseline was built.
 *
 * The values come from the generated shipped_baseline_build.hpp. Only this file and the tests
 * include it, so provider_config.hpp, which declares these functions, builds in any target.
 */
#include "shipped_baseline_build.hpp"

#include "provider_config.hpp"

namespace blasius::config {

presets::OpenMpFamily openmpFamily(const presets::ProviderFacts& facts) {
    return facts.provider == presets::Provider::ShippedBaseline ? kShippedBaselineOpenMpFamily : facts.openmp_family;
}

presets::ThreadControl threadControlFamily(const presets::ProviderFacts& facts) {
    if (facts.provider != presets::Provider::ShippedBaseline) { return facts.thread_control; }
    if (kShippedBaselineThreading == "openmp") { return presets::ThreadControl::Openmp; }
    if (kShippedBaselineThreading == "serial") { return presets::ThreadControl::None; }
    return presets::ThreadControl::Openblas;
}

ThreadingBackend shippedBaselineThreading() {
    if (kShippedBaselineThreading == "openmp") { return ThreadingBackend::OpenMP; }
    if (kShippedBaselineThreading == "serial") { return ThreadingBackend::Sequential; }
    return ThreadingBackend::PThreads;
}

} // namespace blasius::config
