// SPDX-License-Identifier: Apache-2.0
/**
 * @file registry.hpp
 * @brief Provider registry: where the Default search and the Baseline provider
 *        come from.
 *
 * Default search is exactly `Baseline provider -> Shipped baseline`, the
 * same on every platform and width (ADR 0007). There is no system probing:
 * a vendor or system BLAS is reached only by naming it (environment,
 * configuration or the programmatic API). DispatchTable resolves a Slot
 * through the configuration resolver and turns the answer into load
 * candidates with candidatesFor().
 *
 * The Shipped baseline is `libblasius_openblas_<width>` (ext/baseline),
 * found in `<directory of libblasius>/blasius/` through dladdr on libblasius
 * itself, so an install tree can be moved.
 */
#ifndef BLASIUS_PROVIDERS_REGISTRY_HPP
#define BLASIUS_PROVIDERS_REGISTRY_HPP
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "discovery.hpp"
#include "provider_config.hpp"
#include "resolver.hpp"

namespace blasius::providers {

/**
 * @brief True when this build carries a Shipped baseline for `width`.
 *
 * False for a `BLASIUS_BASELINE_LINK=none` build (or a width left out of
 * `BLASIUS_BASELINE_WIDTHS`), which has nothing to fall back on.
 */
bool hasShippedBaseline(config::IndexWidth width);

/**
 * @brief The Shipped baseline for `width` as found in `dir` (the `blasius/` directory holding the
 *        baseline files); empty when this build has none.
 */
std::vector<config::ProviderConfig> shippedBaselineIn(const std::filesystem::path& dir, config::IndexWidth width);

/**
 * @brief The Shipped baseline for `width` located relative to libblasius, tried in order.
 *
 * Empty when this build has none, or when libblasius cannot say where it was loaded from.
 */
std::vector<config::ProviderConfig> shippedBaselineCandidates(config::IndexWidth width);

/**
 * @brief The Shipped baseline's candidates at `width`: the Baseline provider when no `baseline=` is
 *        configured, and the floor under a configured one that cannot load (ADR 0008).
 */
std::vector<config::ProviderConfig> baselineCandidates(config::IndexWidth width);

/**
 * @brief Load candidates for a resolved provider identity (the `provider` or `baseline` field of a
 *        Slot) at `width`, tried in order; the first that prepares is used.
 *
 *   - a path or `lib=` leaf: that one library, with the stated mangling (an
 *     explicit path always wins over discovery);
 *   - `shipped-baseline`: the Shipped baseline (baselineCandidates());
 *   - any other provider word: a registration of that name first (static
 *     link), then what discovery (discovery.hpp) finds for this platform,
 *     width and `threading=` variant, each with its artifact's mangling
 *     unless the spec states its own, and the preset's isolation facts.
 *
 * Empty for `auto`, for the Default search (nothing stated), and for a word
 * that discovery finds nothing for (or that is not offered on `platform`).
 */
std::vector<config::ProviderConfig> candidatesFor(const config::provider_choice& choice, config::IndexWidth width,
                                                  std::optional<presets::Platform> platform = config::hostPlatform(),
                                                  const DiscoveryContext& ctx = {});

/**
 * @brief For a Warning when a word gives no candidate: where discovery looked ("searched
 *        $MKLROOT/lib (unset), /opt/intel/oneapi/mkl/latest/lib"), or "not offered on this
 *        platform".
 *
 * Empty for anything but a provider word.
 */
std::string searchedFor(const config::provider_choice& choice, config::IndexWidth width,
                        std::optional<presets::Platform> platform = config::hostPlatform(), const DiscoveryContext& ctx = {});

/**
 * @brief One load candidate: `lib_path` at `width`, with the facts of `preset` (the provider word,
 *        hooks, OpenMP family, LAPACKE source), the LAPACKE source and OpenMP family `choice`
 *        states over them, and the Symbol mangling `choice` states over `mangling` (an artifact's;
 *        null: plain names). The facts are those of `platform`.
 *
 * How candidatesFor() builds each of its candidates; the `preload` source builds one for a
 * preloaded object with it.
 */
config::ProviderConfig candidateFor(const config::provider_choice& choice, config::IndexWidth width, std::string lib_path,
                                    std::optional<presets::Provider> preset, const presets::Mangling* mangling,
                                    std::optional<presets::Platform> platform = config::hostPlatform());

} // namespace blasius::providers

#endif // BLASIUS_PROVIDERS_REGISTRY_HPP
