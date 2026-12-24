/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file fortran_thunks.c
 * @brief Fortran thunks of the LAPACKE Adapter, compiled once per width.
 *
 * Each thunk takes the name lapack.h gives the Fortran routine (renamed by the
 * Adapter's lapacke_mangling.h), fetches the provider's routine from the
 * Fortran table bound to this thread and forwards every argument, including the
 * hidden string lengths that lapack.h always appends
 * (LAPACK_FORTRAN_STRLEN_END).
 */
#include "lapack.h"

/* Generated thunks: they use lapack.h's types, so they stay after it. */
#include "generated/fortran_thunks.inc"
