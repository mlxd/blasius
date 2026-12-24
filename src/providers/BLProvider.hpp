// SPDX-License-Identifier: Apache-2.0
/**
 * @file BLProvider.hpp
 * @brief BLVariant: an early provider base class, kept for its index-width
 *        concept and not used by the dispatch path.
 *
 * Providers are described by data today (config::ProviderConfig, built from
 * presets/providers.toml) rather than by a class per provider.
 */
#ifndef BLASIUS_PROVIDERS_BLPROVIDER_HPP
#define BLASIUS_PROVIDERS_BLPROVIDER_HPP
#include <concepts>
#include <string>
#include <string_view>

/**
 * @brief BLAS/LAPACK provider base-class.
 *
 * @tparam IndexT Integer index width of the provider (LP64 = int32, ILP64 = int64).
 */
template <std::integral IndexT>
class BLVariant {
  public:
    /** @brief The provider's integer index type. */
    using index_type = IndexT;

    /** @brief A provider over the library @p lib_name. */
    explicit BLVariant(std::string_view lib_name) : lib_name_{lib_name} {}

  private:
    std::string lib_name_;
};

#endif // BLASIUS_PROVIDERS_BLPROVIDER_HPP
