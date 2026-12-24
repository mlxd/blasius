/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file preload_client.c
 * @brief Example 5 — the LD_PRELOAD path, through libblasius_override.
 *
 * libblasius exports only blasius_* names (ADR 0002), so a standard cblas_*
 * reference can only be overridden by something that exports that name. This
 * client opts in twice:
 *
 *   - BLASIUS_COMPAT: the source-level `cblas_ddot` stays the standard,
 *     unprefixed name in the object file (the default would bind it to
 *     blasius_cblas_ddot at compile time, out of anyone's reach);
 *   - it links BLASius::override, whose weak forwarders define the standard
 *     names in a shared library. The reference stays dynamic, and the loader
 *     binds it in scope order: preloaded objects come before DT_NEEDED
 *     libraries, so a preloaded provider wins at zero cost, and without one the
 *     forwarder tail-calls into BLASius's dispatch.
 *
 * Linking the standard names into the executable instead (BLASius::compat)
 * would settle them at static link time, ahead of any preload: a different
 * route, see example 4.
 *
 * Run it with and without LD_PRELOAD and compare BLASIUS_LOG=info output: the
 * provider-load lines disappear when the preload takes over.
 */
#define BLASIUS_COMPAT
#include <stdio.h>

#include <blasius/blasius.h>

int main(void) {
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};

    /* Numerically identical either way — the point is *who* computed it,
     * which BLASIUS_LOG=info reveals. */
    printf("cblas_ddot = %g\n", cblas_ddot(3, x, 1, y, 1));
    return 0;
}
