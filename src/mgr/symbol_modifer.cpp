// SPDX-License-Identifier: Apache-2.0
/**
 * @file symbol_modifer.cpp
 * @brief Symbol mangling: a spec routine name to the name a provider exports
 *        (symbol_modifer.hpp).
 */
#include "symbol_modifer.hpp"

namespace blasius {

std::string mangleSymbol(std::string_view base_name, const config::ProviderConfig& cfg) {
    std::string symbol;
    symbol.reserve(cfg.prefix.size() + base_name.size() + cfg.suffix.size());
    symbol.append(cfg.prefix).append(base_name).append(cfg.suffix);
    return symbol;
}

std::string mangleFortranSymbol(std::string_view base_name, const config::ProviderConfig& cfg) {
    return config::fortranMangling(cfg).mangle(base_name);
}

} // namespace blasius
