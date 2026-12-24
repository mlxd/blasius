/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file embedded.c
 * @brief The registration of one width of the embedded Shipped baseline
 *        (BLASIUS_BASELINE_LINK=embedded; ADR 0003, ADR 0006).
 *
 * It is the generated registration object of the shipped-baseline preset
 * (presets/generated/registration/, the same source as
 * BLASius::static_shipped_baseline_<width>), plus an anchor:
 *
 *     void blasius_embedded_baseline_<width>(void);
 *
 * embed.cmake merges this object with the width's renamed baseline into one
 * relocatable object in which every baseline symbol is local and the anchor
 * stays global (hidden). libblasius
 * calls the anchor before it looks for the embedded registration
 * (src/providers/registry.cpp). That call is what pulls the object out of a
 * static libblasius into the Consumer's final link, and it registers the
 * baseline even when a Consumer's constructor calls BLASius before this
 * object's own constructor has run. A second registration from the same
 * object changes nothing.
 *
 * BLASIUS_EMBEDDED_ILP64 (0 or 1) picks the width.
 */
/** @brief Exempts this file from register_provider.h's refusal on macOS: embed.cmake writes the entries the baseline lacks as 0. */
#define BLASIUS_RP_EMBEDDED_BASELINE
/** @brief The anchor's name at this width: blasius_embedded_baseline_lp64 or _ilp64. */
#if BLASIUS_EMBEDDED_ILP64
#include "registration/blasius_static_shipped_baseline_ilp64.c"
#define BLASIUS_EMBEDDED_ANCHOR blasius_embedded_baseline_ilp64
#else
#include "registration/blasius_static_shipped_baseline_lp64.c"
#define BLASIUS_EMBEDDED_ANCHOR blasius_embedded_baseline_lp64
#endif

/** @brief The anchor libblasius calls: registers this width's embedded baseline (idempotent). */
#ifdef __APPLE__
__attribute__((visibility("default"))) /* embed.cmake hides it: ld -r would make a hidden symbol local */
#endif
void BLASIUS_EMBEDDED_ANCHOR(void);

/* blasius_rp_register_ is the registration header's constructor; calling it again is harmless. */
void BLASIUS_EMBEDDED_ANCHOR(void) { blasius_rp_register_(); }
