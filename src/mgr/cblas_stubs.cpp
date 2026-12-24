// SPDX-License-Identifier: Apache-2.0
/**
 * @file cblas_stubs.cpp
 * @brief CBLAS entry points: the exported, prefixed stub surface.
 *
 * The full CBLAS surface (142 functions, generated into
 * include/blasius/cblas_functions.inc from the vendored netlib
 * cblas.h) is expanded twice:
 *   - LP64  : `blasius_cblas_*` names, 32-bit indices
 *   - ILP64 : `blasius_cblas_*_64` names, 64-bit indices
 *
 * libblasius exports only these prefixed names, strong (ADR 0002). The
 * standard `cblas_*` spellings are the header's (include/blasius/
 * blasius.h) asm-label aliases for them, or come from the separate
 * compat libraries. A stub falls through to the runtime DispatchTable
 * (see stub_dispatch.hpp), lazily resolving the provider named by the
 * BLASIUS_* environment variables or, failing that, probing the
 * registry's default candidates.
 *
 * The ILP64 index is `std::int64_t`, the type the public header's default
 * `blasius_int64` is, so a Consumer calling a `_64` stub through a pointer of
 * the header's type passes Clang's function-type check. The public header is included so the compiler checks each
 * definition against its declaration: a differently spelled index is a
 * conflicting declaration, not a silent mismatch.
 */
#include <cstdint>

#include "stub_dispatch.hpp"

// Only the prefixed declarations: they are what this file defines.
#define BLASIUS_PREFIXED
#include "blasius/blasius.h"

extern "C" {

// LP64 surface: blasius_cblas_* names, 32-bit indices.
#define BLASIUS_INT                    int
#define BL_FN(ret, name, params, args) BLASIUS_DEFINE_STUB(ret, BLASIUS_LP64_STUB_NAME(name), name, params, args, LP64)
#include "blasius/cblas_functions.inc"
#undef BL_FN
#undef BLASIUS_INT

// ILP64 surface: blasius_cblas_*_64 names, 64-bit indices (the header's default blasius_int64).
#define BLASIUS_INT                    std::int64_t
#define BL_FN(ret, name, params, args) BLASIUS_DEFINE_STUB(ret, BLASIUS_ILP64_STUB_NAME(name), name, params, args, ILP64)
#include "blasius/cblas_functions.inc"
#undef BL_FN
#undef BLASIUS_INT

} // extern "C"
