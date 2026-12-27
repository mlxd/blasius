/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file forwarder.h
 * @brief One forwarder: a standard CBLAS, LAPACKE or Fortran name that tail-calls libblasius's
 *        prefixed stub.
 *
 * The compat and Fortran-name archives (one member per routine, hidden weak),
 * the override library (one shared object, default-visibility weak) and the
 * drop-in libraries (dropin_names.c) are built from this header and the same
 * .inc tables the stubs come from, so a name can never forward to a stub that
 * does not exist.
 *
 * A member or the override source defines BLASIUS_FWD_SET, includes
 * forwarder_set.h (which may be included again for another set), then expands
 * a table entry with BL_FN or BL_FORTRAN_FN (see member.h and override.c):
 *
 *   BLASIUS_FWD_SET_LP64    cblas_dgemm     -> blasius_cblas_dgemm      (32-bit integers)
 *                           dgemm_          -> blasius_dgemm_
 *   BLASIUS_FWD_SET_ILP64   cblas_dgemm     -> blasius_cblas_dgemm_64   (64-bit integers)
 *                           dgemm_          -> blasius_dgemm_64_
 *   BLASIUS_FWD_SET_SUFFIX  cblas_dgemm_64  -> blasius_cblas_dgemm_64   (64-bit integers)
 *                           dgemm_64_       -> blasius_dgemm_64_
 *
 * The three sets are the three kinds of standard name: the unsuffixed names of
 * `compat` (LP64), the unsuffixed names of `compat64` (ILP64, -DMKL_ILP64
 * style) and the `_64` names both ship. `fortran` and `fortran64` have the same three.
 *
 * Compiled with optimisation and, where the platform has it, -fno-plt, a
 * forwarder is one indirect jump to the stub: no frame, no second hop. A
 * Fortran one has the stub's own signature, without the hidden CHARACTER
 * lengths (fortran_stubs.cpp), so it is the same jump.
 */
#ifndef BLASIUS_FORWARDER_H
#define BLASIUS_FORWARDER_H

#include <stddef.h>

#include "blasius/blasius_export.h"
#include "blasius/blasius_types.h"

/** @brief The COMPLEX result of a Fortran function: C's own type, as the stub has it (fortran_complex.c). */
typedef float _Complex blasius_complex_float_result;
/** @brief The same for a COMPLEX*16 result. */
typedef double _Complex blasius_complex_double_result;

/** @brief A row of the Fortran list with a COMPLEX result: BL_FORTRAN_FN with that result type. */
#define BL_FORTRAN_COMPLEX(ret, name, params, args) BL_FORTRAN_FN(ret##_result, name, params, args)

/**
 * @brief `return` unless the routine returns void, as BLASIUS_FWD_RETURN(ret).
 *
 * `return f();` in a void function is only a GNU extension, and -Wpedantic
 * builds reject it. The probe is the usual preprocessor one:
 * BLASIUS_FWD_PROBE_void expands to two tokens, so the second argument of
 * BLASIUS_FWD_SECOND_ is 1 for void and 0 for anything else (the pasted name
 * is then an undefined macro, one token). The other macros in this group are
 * its helpers.
 */
#define BLASIUS_FWD_PROBE_void         ~, 1
#define BLASIUS_FWD_SECOND_(a, b, ...) b
#define BLASIUS_FWD_IS_VOID_(...)      BLASIUS_FWD_SECOND_(__VA_ARGS__, 0, 0)
#define BLASIUS_FWD_IS_VOID(ret)       BLASIUS_FWD_IS_VOID_(BLASIUS_FWD_PROBE_##ret)
#define BLASIUS_FWD_CAT_(a, b)         a##b
#define BLASIUS_FWD_CAT(a, b)          BLASIUS_FWD_CAT_(a, b)
#define BLASIUS_FWD_RETURN_1
#define BLASIUS_FWD_RETURN_0    return
#define BLASIUS_FWD_RETURN(ret) BLASIUS_FWD_CAT(BLASIUS_FWD_RETURN_, BLASIUS_FWD_IS_VOID(ret))

/**
 * @brief Declare the prefixed stub @p target and define the standard name @p symbol as a tail call to it.
 *
 * `attr` is the symbol's linkage attribute (hidden weak for compat, default
 * visibility weak for override). The prefixed stub is declared with
 * BLASIUS_API: it lives in libblasius, so it must not be hidden here even when
 * the whole translation unit is compiled -fvisibility=hidden.
 *
 * @param attr   Linkage attribute of the forwarder.
 * @param ret    Return type.
 * @param symbol The standard name defined here.
 * @param target The libblasius stub it forwards to.
 * @param params Parenthesised parameter list.
 * @param args   Parenthesised argument list.
 */
#define BLASIUS_FWD(attr, ret, symbol, target, params, args) \
    BLASIUS_API ret target params;                           \
    attr ret symbol params { BLASIUS_FWD_RETURN(ret) target args; }

#endif /* BLASIUS_FORWARDER_H */
