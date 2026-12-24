/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file abi/provider_spec.hpp
 * @brief A Provider spec: one provider identity, as a struct and as text.
 *
 * Before BLASius can dispatch to a provider it has to know what the provider
 * is: which library, under which Symbol mangling, with which LAPACKE and CBLAS source,
 * OpenMP runtime and threading variant. A Provider spec (GLOSSARY.md) holds
 * that identity. It is always taken whole from one configuration source,
 * never merged field by field across sources, so a provider is never opened
 * under a mangling meant for another (ADR 0004).
 *
 * As text a spec is one string, the form the environment, the config file
 * and the Python bindings use:
 *
 *     spec  := (name | path | "lib=" leaf) ("," key "=" value)*
 *     name  := a provider word (e.g. mkl) or "auto"; a word starts with a
 *              letter or '_' and goes on with letters, digits, '_', '.', '+',
 *              '-' and '@' (a later duplicate registration of a statically
 *              linked provider is `word@<object file name>`, ADR 0003)
 *     path  := anything containing '/'; opened as given, with no search
 *     leaf  := a library name handed to the loader's own search (Linux only)
 *     key   := prefix | suffix | fortran_prefix | fortran_suffix |
 *              binding | lapacke | omp | threading | backend |
 *              fortran_returns | cblas
 *
 * A backslash before a comma escapes it in any string. Examples:
 *
 *     mkl
 *     mkl,threading=serial
 *     /opt/lib/libopenblas64_.so,suffix=64_
 *     lib=libopenblas.so.0,binding=runtime_load
 *     /opt/lib/libg77lapack.so,fortran_returns=f2c
 *
 * The struct is zero-initialised: a NULL string and an enum value of 0
 * (`UNSET`) both mean "not stated". An empty string is a stated value
 * (`prefix=` states an empty prefix). The struct may grow at any 0.N minor.
 *
 * Nothing here throws or aborts, and the header is valid C and C++.
 *
 * @code
 * char storage[256];
 * blasius_provider_spec spec;
 * if (blasius_provider_spec_parse("mkl,threading=serial", &spec, storage,
 *                                 sizeof storage, NULL) == BLASIUS_STATUS_OK) {
 *     blasius_set_provider(BLASIUS_DENSE_ALL, &spec);
 * }
 * @endcode
 */
#ifndef BLASIUS_ABI_PROVIDER_SPEC_HPP
#define BLASIUS_ABI_PROVIDER_SPEC_HPP

// NOLINTBEGIN(performance-enum-size): a C API enum is int-sized, as its C enum is

#include <cstddef>

#include "../blasius_export.h"
#include "status.hpp"

// NOLINTNEXTLINE(modernize-concat-nested-namespaces): C++11, the floor for C++ readers of the C headers
namespace blasius {
namespace abi {
/** @brief Binding mode: how BLASius obtains a provider's entry points (GLOSSARY.md). */
enum class binding : int {
    unset = 0,    /**< Not stated: BLASius picks from the identity. */
    runtime_load, /**< BLASius opens the library itself (`dlopen`). */
    dynamic_link, /**< The loader already mapped it as a dependency. */
    static_link,  /**< Linked into the same image and registered at build time (ADR 0003). */
    preload,      /**< Taken from an object preloaded into the process. */
};

/** @brief Where a provider's LAPACKE comes from. */
enum class lapacke : int {
    unset = 0, /**< Not stated: the preset's choice, else ::BLASIUS_LAPACKE_AUTO. */
    auto_,     /**< Native when the provider exports LAPACKE, else the LAPACKE Adapter. */
    native,    /**< The provider's own LAPACKE symbols only. */
    adapter,   /**< The LAPACKE Adapter over the provider's Fortran-style LAPACK. */
};

/** @brief The OpenMP runtime family a provider links; two families cannot share a process. */
enum class omp : int {
    unset = 0, /**< Not stated: taken from the preset, else not checked. */
    gnu,       /**< libgomp. */
    llvm,      /**< libomp. */
    intel,     /**< libiomp5. */
    none,      /**< No OpenMP runtime. */
};

/** @brief A provider's threading variant, for providers that ship both. */
enum class threading : int {
    unset = 0, /**< Not stated: the preset's default. */
    threaded,  /**< The multi-threaded build. */
    serial,    /**< The sequential build. */
};

/**
 * @brief How a provider's Fortran-style functions return their result: its
 *        Fortran return convention (GLOSSARY.md; ADR 0012).
 *
 * Fortran functions such as `?lange` and `?dot` return a value, and compilers
 * disagree on how: in a register or through a hidden first pointer argument,
 * and REAL as `float` or widened to `double`. The Adapters must call each
 * provider the way it was built. The convention is never probed: state it for
 * a provider built otherwise than GNU.
 */
enum class fortran_returns : int {
    unset = 0, /**< Not stated: the preset's, else ::BLASIUS_FORTRAN_RETURNS_GNU. */
    gnu,       /**< gfortran, Flang: REAL as float, COMPLEX in registers as C `_Complex`. */
    intel,     /**< REAL as float, COMPLEX through a hidden first pointer argument. */
    f2c,       /**< f2c, g77: REAL widened to double, COMPLEX through a hidden first pointer. */
};

/**
 * @brief Where a provider's CBLAS comes from (ADR 0012).
 *
 * The same three choices as ::blasius_lapacke, for the CBLAS Surface: the
 * CBLAS Adapter serves `cblas_*` over a provider's Fortran BLAS (`dgemm_`).
 */
enum class cblas : int {
    unset = 0, /**< Not stated: the preset's choice, else ::BLASIUS_CBLAS_AUTO. */
    auto_,     /**< Per routine: native, else the CBLAS Adapter, else a Gap. */
    native,    /**< The provider's own `cblas_*` symbols only. */
    adapter,   /**< The CBLAS Adapter over the provider's Fortran BLAS, for every routine. */
};

/** @brief The Backend (the hardware) a provider runs on. Reserved: CPU is the only Backend today. */
enum class backend : int {
    unset = 0, /**< Not stated: CPU. */
    cpu,       /**< The host CPU. */
};

/**
 * @brief One provider identity as configuration states it.
 *
 * Exactly one of `name`, `path` and `lib` names the provider; every other
 * field refines it. Zero-initialise the struct and set what you state.
 *
 * Ownership: the struct only points at strings. They must outlive every call
 * that takes the spec; BLASius copies what it keeps.
 */
struct provider_spec {
    const char* name;                                /**< A provider word (e.g. "openblas", "mkl") or "auto". */
    const char* path;                                /**< A library path; contains '/' and is opened as given. */
    const char* lib;                                 /**< A library leaf name for the loader's own search (Linux only). */
    const char* prefix;                              /**< Symbol mangling: prepended to each spec name. */
    const char* suffix;                              /**< Symbol mangling: appended to each spec name. */
    const char* fortran_prefix;                      /**< Fortran Symbol mangling prefix; derived from `prefix` when NULL. */
    const char* fortran_suffix;                      /**< Fortran Symbol mangling suffix; derived from `suffix` when NULL. */
    ::blasius::abi::binding binding;                 /**< The Binding mode. */
    ::blasius::abi::lapacke lapacke;                 /**< Where LAPACKE comes from. */
    ::blasius::abi::omp omp;                         /**< The OpenMP runtime family. */
    ::blasius::abi::threading threading;             /**< The threading variant. */
    ::blasius::abi::backend backend;                 /**< The Backend; reserved. */
    ::blasius::abi::fortran_returns fortran_returns; /**< The Fortran return convention. */
    ::blasius::abi::cblas cblas;                     /**< Where CBLAS comes from. */
};
} // namespace abi
} // namespace blasius

/**
 * @brief Parse spec text into a ::blasius_provider_spec.
 *
 * Every string in `*out` points into `storage`, so the parse needs no
 * allocation and the caller decides where the bytes live.
 *
 * @param[in]  text    The spec text, NUL-terminated; NULL is the empty text.
 * @param[out] out     The parsed spec; zeroed on any result but
 *                     ::BLASIUS_STATUS_OK.
 * @param[out] storage Where the strings of `*out` land; must outlive `*out`.
 * @param      cap     The size of `storage` in bytes. `strlen(text) + 1` is
 *                     always enough.
 * @param[out] needed  If non-NULL, receives the bytes the strings need.
 * @retval BLASIUS_STATUS_OK                  Parsed.
 * @retval BLASIUS_STATUS_BUFFER_TOO_SMALL    `cap` is below `*needed`.
 * @retval BLASIUS_STATUS_UNKNOWN_KEY         A key the grammar does not have.
 * @retval BLASIUS_STATUS_BAD_VALUE           A value the key does not accept, or malformed text.
 * @retval BLASIUS_STATUS_INCOMPLETE_IDENTITY No name, path or `lib=`.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_provider_spec_parse(const char* text, ::blasius::abi::provider_spec* out,
                                                                          char* storage, std::size_t cap, std::size_t* needed);

/**
 * @brief Format a ::blasius_provider_spec as spec text, escaping commas.
 *
 * The inverse of blasius_provider_spec_parse(): parsing the result gives back
 * an equal spec.
 *
 * @param[in]  spec   The spec to format.
 * @param[out] buf    Receives the text, NUL-terminated; left as an empty
 *                    string when `cap` is too small (and non-zero).
 * @param      cap    The size of `buf` in bytes.
 * @param[out] needed If non-NULL, receives the bytes the text needs,
 *                    including the NUL.
 * @retval BLASIUS_STATUS_OK                  Formatted.
 * @retval BLASIUS_STATUS_BUFFER_TOO_SMALL    `cap` is below `*needed`.
 * @retval BLASIUS_STATUS_INCOMPLETE_IDENTITY None of name, path and lib is set.
 * @retval BLASIUS_STATUS_BAD_VALUE           More than one of them is set, or a field holds something the grammar cannot
 *                                            express.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_provider_spec_format(const ::blasius::abi::provider_spec* spec, char* buf,
                                                                           std::size_t cap, std::size_t* needed);

// NOLINTEND(performance-enum-size)

#endif /* BLASIUS_ABI_PROVIDER_SPEC_HPP */
