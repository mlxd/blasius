// SPDX-License-Identifier: Apache-2.0
/**
 * @file fortran_mangling.hpp
 * @brief Fortran Symbol mangling: how a provider names its Fortran-style
 *        routines.
 *
 * Separate from the C mangling (ProviderConfig prefix/suffix) because
 * the two diverge: Accelerate's C names are plain but its Fortran
 * names are `dgetrf$NEWLAPACK`, with no trailing underscore. Kept free
 * of any Adapter dependency so a later Fortran surface can reuse it.
 *
 * symbol = prefix + base + ("_" if trailing_underscore) + suffix
 *
 *   plain gfortran   : dgetrf -> dgetrf_
 *   scipy-openblas64 : dgetrf -> scipy_dgetrf_64_
 *   Accelerate LP64  : dgetrf -> dgetrf$NEWLAPACK
 *   Accelerate ILP64 : dgetrf -> dgetrf$NEWLAPACK$ILP64
 */
#ifndef BLASIUS_CONFIG_FORTRAN_MANGLING_HPP
#define BLASIUS_CONFIG_FORTRAN_MANGLING_HPP
#include <string>
#include <string_view>

namespace blasius::config {

/**
 * @brief A provider's Fortran Symbol mangling: the prefix and suffix around a Fortran base name.
 *
 * Kept apart from the C mangling: by default derived from it, but a provider may state its own
 * (GLOSSARY.md, "Fortran Symbol mangling").
 */
struct FortranMangling {
    std::string prefix; /**< before the base name */
    std::string suffix; /**< after the base name (trailing underscore included) */
    bool trailing_underscore{true};

    /** @brief Provider symbol for the Fortran routine `base` (lower case, "dgetrf"). */
    [[nodiscard]] std::string mangle(std::string_view base) const {
        std::string symbol;
        symbol.reserve(prefix.size() + base.size() + 1 + suffix.size());
        symbol.append(prefix).append(base);
        if (trailing_underscore) { symbol.push_back('_'); }
        symbol.append(suffix);
        return symbol;
    }

    /**
     * @brief The rule BLASius has always applied (OpenBLAS SYMBOLSUFFIX placement): the C prefix
     *        and suffix around `base_`.
     *
     * This is the default for any provider whose preset sets no Fortran mangling of its own.
     */
    [[nodiscard]] static FortranMangling fromCRule(std::string_view c_prefix, std::string_view c_suffix) {
        return {.prefix = std::string{c_prefix}, .suffix = std::string{c_suffix}, .trailing_underscore = true};
    }

    /**
     * @brief Accelerate's `$NEWLAPACK` family (macOS 13.3+); `ilp64` selects the `$NEWLAPACK$ILP64`
     *        variant.
     */
    [[nodiscard]] static FortranMangling accelerate(bool ilp64) {
        return {.prefix = "", .suffix = ilp64 ? "$NEWLAPACK$ILP64" : "$NEWLAPACK", .trailing_underscore = false};
    }

    friend bool operator==(const FortranMangling&, const FortranMangling&) = default;
};

} // namespace blasius::config

#endif // BLASIUS_CONFIG_FORTRAN_MANGLING_HPP
