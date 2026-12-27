/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_provider_spec.h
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
/* Generated from abi/provider_spec.hpp by tools/gen_c_headers.py: do not edit (docs/DEVELOPMENT.md). */
#ifndef BLASIUS_PROVIDER_SPEC_H
#define BLASIUS_PROVIDER_SPEC_H

#include <stddef.h>

#include "blasius_export.h"
#include "blasius_status.h"

#ifdef __cplusplus
#include "abi/c_enumerator.hpp"
#include "abi/provider_spec.hpp"

using blasius_binding = ::blasius::abi::binding;
constexpr ::blasius::abi::c_enumerator<blasius_binding> BLASIUS_BINDING_UNSET(blasius_binding::unset);
constexpr ::blasius::abi::c_enumerator<blasius_binding> BLASIUS_BINDING_RUNTIME_LOAD(blasius_binding::runtime_load);
constexpr ::blasius::abi::c_enumerator<blasius_binding> BLASIUS_BINDING_DYNAMIC_LINK(blasius_binding::dynamic_link);
constexpr ::blasius::abi::c_enumerator<blasius_binding> BLASIUS_BINDING_STATIC_LINK(blasius_binding::static_link);
constexpr ::blasius::abi::c_enumerator<blasius_binding> BLASIUS_BINDING_PRELOAD(blasius_binding::preload);
using blasius_lapacke = ::blasius::abi::lapacke;
constexpr ::blasius::abi::c_enumerator<blasius_lapacke> BLASIUS_LAPACKE_UNSET(blasius_lapacke::unset);
constexpr ::blasius::abi::c_enumerator<blasius_lapacke> BLASIUS_LAPACKE_AUTO(blasius_lapacke::auto_);
constexpr ::blasius::abi::c_enumerator<blasius_lapacke> BLASIUS_LAPACKE_NATIVE(blasius_lapacke::native);
constexpr ::blasius::abi::c_enumerator<blasius_lapacke> BLASIUS_LAPACKE_ADAPTER(blasius_lapacke::adapter);
using blasius_omp = ::blasius::abi::omp;
constexpr ::blasius::abi::c_enumerator<blasius_omp> BLASIUS_OMP_UNSET(blasius_omp::unset);
constexpr ::blasius::abi::c_enumerator<blasius_omp> BLASIUS_OMP_GNU(blasius_omp::gnu);
constexpr ::blasius::abi::c_enumerator<blasius_omp> BLASIUS_OMP_LLVM(blasius_omp::llvm);
constexpr ::blasius::abi::c_enumerator<blasius_omp> BLASIUS_OMP_INTEL(blasius_omp::intel);
constexpr ::blasius::abi::c_enumerator<blasius_omp> BLASIUS_OMP_NONE(blasius_omp::none);
using blasius_threading = ::blasius::abi::threading;
constexpr ::blasius::abi::c_enumerator<blasius_threading> BLASIUS_THREADING_UNSET(blasius_threading::unset);
constexpr ::blasius::abi::c_enumerator<blasius_threading> BLASIUS_THREADING_THREADED(blasius_threading::threaded);
constexpr ::blasius::abi::c_enumerator<blasius_threading> BLASIUS_THREADING_SERIAL(blasius_threading::serial);
using blasius_fortran_returns = ::blasius::abi::fortran_returns;
constexpr ::blasius::abi::c_enumerator<blasius_fortran_returns> BLASIUS_FORTRAN_RETURNS_UNSET(blasius_fortran_returns::unset);
constexpr ::blasius::abi::c_enumerator<blasius_fortran_returns> BLASIUS_FORTRAN_RETURNS_GNU(blasius_fortran_returns::gnu);
constexpr ::blasius::abi::c_enumerator<blasius_fortran_returns> BLASIUS_FORTRAN_RETURNS_INTEL(blasius_fortran_returns::intel);
constexpr ::blasius::abi::c_enumerator<blasius_fortran_returns> BLASIUS_FORTRAN_RETURNS_F2C(blasius_fortran_returns::f2c);
using blasius_cblas = ::blasius::abi::cblas;
constexpr ::blasius::abi::c_enumerator<blasius_cblas> BLASIUS_CBLAS_UNSET(blasius_cblas::unset);
constexpr ::blasius::abi::c_enumerator<blasius_cblas> BLASIUS_CBLAS_AUTO(blasius_cblas::auto_);
constexpr ::blasius::abi::c_enumerator<blasius_cblas> BLASIUS_CBLAS_NATIVE(blasius_cblas::native);
constexpr ::blasius::abi::c_enumerator<blasius_cblas> BLASIUS_CBLAS_ADAPTER(blasius_cblas::adapter);
using blasius_backend = ::blasius::abi::backend;
constexpr ::blasius::abi::c_enumerator<blasius_backend> BLASIUS_BACKEND_UNSET(blasius_backend::unset);
constexpr ::blasius::abi::c_enumerator<blasius_backend> BLASIUS_BACKEND_CPU(blasius_backend::cpu);
using blasius_provider_spec = ::blasius::abi::provider_spec;
#else

/** @brief Binding mode: how BLASius obtains a provider's entry points (GLOSSARY.md). */
typedef enum blasius_binding {
    BLASIUS_BINDING_UNSET = 0,        /**< Not stated: BLASius picks from the identity. */
    BLASIUS_BINDING_RUNTIME_LOAD = 1, /**< BLASius opens the library itself (`dlopen`). */
    BLASIUS_BINDING_DYNAMIC_LINK = 2, /**< The loader already mapped it as a dependency. */
    BLASIUS_BINDING_STATIC_LINK = 3,  /**< Linked into the same image and registered at build time (ADR 0003). */
    BLASIUS_BINDING_PRELOAD = 4,      /**< Taken from an object preloaded into the process. */
} blasius_binding;

/** @brief Where a provider's LAPACKE comes from. */
typedef enum blasius_lapacke {
    BLASIUS_LAPACKE_UNSET = 0,   /**< Not stated: the preset's choice, else ::BLASIUS_LAPACKE_AUTO. */
    BLASIUS_LAPACKE_AUTO = 1,    /**< Native when the provider exports LAPACKE, else the LAPACKE Adapter. */
    BLASIUS_LAPACKE_NATIVE = 2,  /**< The provider's own LAPACKE symbols only. */
    BLASIUS_LAPACKE_ADAPTER = 3, /**< The LAPACKE Adapter over the provider's Fortran-style LAPACK. */
} blasius_lapacke;

/** @brief The OpenMP runtime family a provider links; two families cannot share a process. */
typedef enum blasius_omp {
    BLASIUS_OMP_UNSET = 0, /**< Not stated: taken from the preset, else not checked. */
    BLASIUS_OMP_GNU = 1,   /**< libgomp. */
    BLASIUS_OMP_LLVM = 2,  /**< libomp. */
    BLASIUS_OMP_INTEL = 3, /**< libiomp5. */
    BLASIUS_OMP_NONE = 4,  /**< No OpenMP runtime. */
} blasius_omp;

/** @brief A provider's threading variant, for providers that ship both. */
typedef enum blasius_threading {
    BLASIUS_THREADING_UNSET = 0,    /**< Not stated: the preset's default. */
    BLASIUS_THREADING_THREADED = 1, /**< The multi-threaded build. */
    BLASIUS_THREADING_SERIAL = 2,   /**< The sequential build. */
} blasius_threading;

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
typedef enum blasius_fortran_returns {
    BLASIUS_FORTRAN_RETURNS_UNSET = 0, /**< Not stated: the preset's, else ::BLASIUS_FORTRAN_RETURNS_GNU. */
    BLASIUS_FORTRAN_RETURNS_GNU = 1,   /**< gfortran, Flang: REAL as float, COMPLEX in registers as C `_Complex`. */
    BLASIUS_FORTRAN_RETURNS_INTEL = 2, /**< REAL as float, COMPLEX through a hidden first pointer argument. */
    BLASIUS_FORTRAN_RETURNS_F2C = 3,   /**< f2c, g77: REAL widened to double, COMPLEX through a hidden first pointer. */
} blasius_fortran_returns;

/**
 * @brief Where a provider's CBLAS comes from (ADR 0012).
 *
 * The same three choices as ::blasius_lapacke, for the CBLAS Surface: the
 * CBLAS Adapter serves `cblas_*` over a provider's Fortran BLAS (`dgemm_`).
 */
typedef enum blasius_cblas {
    BLASIUS_CBLAS_UNSET = 0,   /**< Not stated: the preset's choice, else ::BLASIUS_CBLAS_AUTO. */
    BLASIUS_CBLAS_AUTO = 1,    /**< Per routine: native, else the CBLAS Adapter, else a Gap. */
    BLASIUS_CBLAS_NATIVE = 2,  /**< The provider's own `cblas_*` symbols only. */
    BLASIUS_CBLAS_ADAPTER = 3, /**< The CBLAS Adapter over the provider's Fortran BLAS, for every routine. */
} blasius_cblas;

/** @brief The Backend (the hardware) a provider runs on. Reserved: CPU is the only Backend today. */
typedef enum blasius_backend {
    BLASIUS_BACKEND_UNSET = 0, /**< Not stated: CPU. */
    BLASIUS_BACKEND_CPU = 1,   /**< The host CPU. */
} blasius_backend;

/**
 * @brief One provider identity as configuration states it.
 *
 * Exactly one of `name`, `path` and `lib` names the provider; every other
 * field refines it. Zero-initialise the struct and set what you state.
 *
 * Ownership: the struct only points at strings. They must outlive every call
 * that takes the spec; BLASius copies what it keeps.
 */
typedef struct blasius_provider_spec {
    const char* name;                        /**< A provider word (e.g. "openblas", "mkl") or "auto". */
    const char* path;                        /**< A library path; contains '/' and is opened as given. */
    const char* lib;                         /**< A library leaf name for the loader's own search (Linux only). */
    const char* prefix;                      /**< Symbol mangling: prepended to each spec name. */
    const char* suffix;                      /**< Symbol mangling: appended to each spec name. */
    const char* fortran_prefix;              /**< Fortran Symbol mangling prefix; derived from `prefix` when NULL. */
    const char* fortran_suffix;              /**< Fortran Symbol mangling suffix; derived from `suffix` when NULL. */
    blasius_binding binding;                 /**< The Binding mode. */
    blasius_lapacke lapacke;                 /**< Where LAPACKE comes from. */
    blasius_omp omp;                         /**< The OpenMP runtime family. */
    blasius_threading threading;             /**< The threading variant. */
    blasius_backend backend;                 /**< The Backend; reserved. */
    blasius_fortran_returns fortran_returns; /**< The Fortran return convention. */
    blasius_cblas cblas;                     /**< Where CBLAS comes from. */
} blasius_provider_spec;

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
BLASIUS_API blasius_status blasius_provider_spec_parse(const char* text, blasius_provider_spec* out, char* storage, size_t cap,
                                                       size_t* needed);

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
BLASIUS_API blasius_status blasius_provider_spec_format(const blasius_provider_spec* spec, char* buf, size_t cap, size_t* needed);

#endif

#endif /* BLASIUS_PROVIDER_SPEC_H */
