/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file public_headers.c
 * @brief Brings every public C header under `lint.clang-tidy` as a Consumer
 *        includes it.
 *
 * `lint.clang-tidy` analyses the translation units in the compile database
 * under `src/` and the headers they include. A public header that no library
 * source includes (redirect.h and register_provider.h are for Consumers only)
 * would never be analysed. This unit and public_headers.cpp include every
 * public header, so the gate covers them all; `tools/ci/run_clang_tidy.py`
 * fails when a header under `include/blasius/` is missing from both.
 *
 * Built only with `BLASIUS_ENABLE_LINT` (cmake/Lint.cmake), as an object
 * library that nothing links, and without `BLASIUS_BUILDING`: the headers are
 * seen as a Consumer sees them.
 */

/* redirect.h goes first, as a Consumer force-includes it: it must precede
 * the declarations it renames. */
#include <blasius/redirect.h>
/* The rest of the public C headers. */
#include <blasius/blasius.h>
#include <blasius/blasius_config.h>
#include <blasius/blasius_export.h>
#include <blasius/blasius_gpu.h>
#include <blasius/blasius_int.h>
#include <blasius/blasius_lapack_info.h>
#include <blasius/blasius_name_macros.h>
#include <blasius/blasius_provider_spec.h>
#include <blasius/blasius_runtime.h>
#include <blasius/blasius_sparse.h>
#include <blasius/blasius_status.h>
#include <blasius/blasius_types.h>
#include <blasius/blasius_width.h>

/* register_provider.h expands into a symbol table and a constructor for the
 * provider these name; the prefix keeps its names off the standard ones. */
#ifndef __APPLE__
#define BLASIUS_PROVIDER_NAME   "lintblas"
#define BLASIUS_PROVIDER_WIDTH  BLASIUS_WIDTH_LP64
#define BLASIUS_PROVIDER_PREFIX lint_
#include <blasius/register_provider.h>
#endif
