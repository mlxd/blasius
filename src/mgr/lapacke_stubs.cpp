// SPDX-License-Identifier: Apache-2.0
/**
 * @file lapacke_stubs.cpp
 * @brief LAPACKE entry points: the exported, prefixed stub surface, LAPACK
 *        edition.
 *
 * The full LAPACKE surface (2483 functions, high-level and _work
 * middle-level interfaces, generated into
 * include/blasius/lapacke_functions.inc from the vendored lapacke.h)
 * is expanded twice, all but the two routines written out below:
 *   - LP64  : `blasius_LAPACKE_*` names, 32-bit lapack_int
 *   - ILP64 : `blasius_LAPACKE_*_64` names, 64-bit lapack_int
 *
 * Naming, resolution, mangling and lazy provider loading are identical
 * to the CBLAS surface (cblas_stubs.cpp); the same provider presets
 * apply since LAPACKE symbols follow the same provider conventions
 * (scipy_LAPACKE_dgesv, LAPACKE_dgesv64_, ...). A routine the Active
 * provider serves through the LAPACKE Adapter goes through the same
 * stub, whose table entry is then the routine's composite entry
 * (lapacke_route.hpp).
 *
 * LAPACKE_set_nancheck and LAPACKE_get_nancheck are not dispatched:
 * they read and write the process-wide `nancheck`
 * field, so they are written out below instead. The table expanded here,
 * generated/lapacke_dispatched.inc, is lapacke_functions.inc without them
 * (tools/gen_dense_cpp.py).
 *
 * Complex-value and callback parameter ABI notes live in
 * include/blasius/blasius_types.h.
 *
 * The ILP64 `lapack_int` is `std::int64_t`, the public header's default
 * `blasius_int64`; the header is included so the
 * compiler checks each definition against its declaration, as in
 * cblas_stubs.cpp.
 */
#include <cstdint>

#include "blasius/blasius_types.h"
#include "compiler.hpp"
#include "configuration.hpp"
#include "stub_dispatch.hpp"

// Only the prefixed declarations: they are what this file defines.
#define BLASIUS_PREFIXED
#include "blasius/blasius.h"

extern "C" {

// LP64 surface: blasius_LAPACKE_* names, 32-bit indices.
#define BLASIUS_INT                    int
#define BL_FN(ret, name, params, args) BLASIUS_DEFINE_STUB(ret, BLASIUS_LP64_STUB_NAME(name), name, params, args, LP64)
#include "generated/lapacke_dispatched.inc"
#undef BL_FN
#undef BLASIUS_INT

// ILP64 surface: blasius_LAPACKE_*_64 names, 64-bit indices (the header's default blasius_int64).
#define BLASIUS_INT                    std::int64_t
#define BL_FN(ret, name, params, args) BLASIUS_DEFINE_STUB(ret, BLASIUS_ILP64_STUB_NAME(name), name, params, args, ILP64)
#include "generated/lapacke_dispatched.inc"
#undef BL_FN
#undef BLASIUS_INT

// The NaN-check pair, the same at both widths. `set` is an Application
// override of `nancheck`, made by the caller, and applies at once; `get`
// returns the effective value.
BLASIUS_API void blasius_LAPACKE_set_nancheck(int flag) { blasius::detail::lapackeSetNancheck(flag, BLASIUS_RETURN_ADDRESS()); }
BLASIUS_API int blasius_LAPACKE_get_nancheck(void) { return blasius::detail::lapackeGetNancheck(); }
BLASIUS_API void blasius_LAPACKE_set_nancheck_64(int flag) { blasius::detail::lapackeSetNancheck(flag, BLASIUS_RETURN_ADDRESS()); }
BLASIUS_API int blasius_LAPACKE_get_nancheck_64(void) { return blasius::detail::lapackeGetNancheck(); }

} // extern "C"
