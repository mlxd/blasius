/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file dropin_names.c
 * @brief The exported names of a drop-in library, each a tail call to libblasius's prefixed stub.
 *
 * dropin.c says what the libraries are. src/compat/CMakeLists.txt gives the spelling:
 *
 *   BLASIUS_DROPIN_PREFIX, _C_SUFFIX, _FORTRAN_SUFFIX   what goes around a routine's name
 *   BLASIUS_DROPIN_ILP64                                whether the calls go to the 64-bit stubs
 *
 * and leaves out what the library is not to have: BL_NO_FORTRAN_BLAS, BL_NO_FORTRAN_LAPACK,
 * BLASIUS_DROPIN_NO_CBLAS, BLASIUS_DROPIN_NO_LAPACKE.
 */
#include "forwarder.h"

#if BLASIUS_DROPIN_ILP64
#define BLASIUS_INT       blasius_int64
#define BL_TARGET_C       _64
#define BL_TARGET_FORTRAN _64_
#else
#define BLASIUS_INT blasius_int
#define BL_TARGET_C
#define BL_TARGET_FORTRAN _
#endif

/* Two steps, so that the arguments are expanded before they are joined. */
#define BL_JOIN_(prefix, name, suffix) prefix##name##suffix
#define BL_JOIN(prefix, name, suffix)  BL_JOIN_(prefix, name, suffix)

#define BL_EXPORT                      __attribute__((visibility("default")))
#define BL_FN(ret, name, params, args)                                                                                               \
    BLASIUS_FWD(BL_EXPORT, ret, BL_JOIN(BLASIUS_DROPIN_PREFIX, name, BLASIUS_DROPIN_C_SUFFIX), BL_JOIN(blasius_, name, BL_TARGET_C), \
                params, args)
#define BL_FORTRAN_FN(ret, name, params, args)                                                       \
    BLASIUS_FWD(BL_EXPORT, ret, BL_JOIN(BLASIUS_DROPIN_PREFIX, name, BLASIUS_DROPIN_FORTRAN_SUFFIX), \
                BL_JOIN(blasius_, name, BL_TARGET_FORTRAN), params, args)

/* X-macro tables: they expand the two macros above, so they stay after them. */
#include "generated/fortran_signatures.inc"
#ifndef BLASIUS_DROPIN_NO_CBLAS
#include "blasius/cblas_functions.inc"
#endif
#ifndef BLASIUS_DROPIN_NO_LAPACKE
#include "blasius/lapacke_functions.inc"
#endif
