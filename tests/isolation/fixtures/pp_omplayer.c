/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pp_omplayer.c
 * @brief The lazy OpenMP provider's threading layer, linked -z lazy.
 *
 * Its `__kmpc_fork_call` is undefined here and binds, at the first parallel region, to whatever
 * runtime is in global scope by then.
 */
#include "pp_common.h"

extern void __kmpc_fork_call(void);

FX_API void fxl_fork(void) { __kmpc_fork_call(); }
