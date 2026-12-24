// SPDX-License-Identifier: Apache-2.0
/**
 * @file symbol_modifer.hpp
 * @brief Symbol-mangling engine.
 *
 * Maps a canonical BLAS/LAPACK base name to the provider-specific
 * symbol name by applying the prefix/suffix conventions carried in a
 * ProviderConfig. Examples:
 *   scipy-openblas32 : cblas_dgemm -> scipy_cblas_dgemm
 *   scipy-openblas64 : cblas_dgemm -> scipy_cblas_dgemm64_
 *                      dgemm (Fortran) -> scipy_dgemm_64_
 *   netlib ILP64     : dgemm (Fortran) -> dgemm_64
 *   oneMKL           : cblas_dgemm -> cblas_dgemm
 */
#ifndef BLASIUS_MGR_SYMBOL_MODIFER_HPP
#define BLASIUS_MGR_SYMBOL_MODIFER_HPP
#include <string>
#include <string_view>

#include "provider_config.hpp"

namespace blasius {

/** @brief Provider symbol for a C-interface base name: prefix + base + suffix. */
std::string mangleSymbol(std::string_view base_name, const config::ProviderConfig& cfg);

/**
 * @brief Provider symbol for a Fortran-interface base name under the provider's Fortran Symbol
 *        mangling (config::fortranMangling).
 *
 * Without an explicit rule this is prefix + base + "_" + suffix, the OpenBLAS SYMBOLSUFFIX
 * placement (dgemm -> dgemm_64_); see fortran_mangling.hpp.
 */
std::string mangleFortranSymbol(std::string_view base_name, const config::ProviderConfig& cfg);

} // namespace blasius

#endif // BLASIUS_MGR_SYMBOL_MODIFER_HPP
