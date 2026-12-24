/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file override.c
 * @brief libblasius_override.so: shared weak forwarders for every standard CBLAS and LAPACKE name
 *        (LP64 unsuffixed plus the `_64` names), each a tail call to the prefixed stub in
 *        libblasius.
 *
 * ADR 0002.
 *
 * A Consumer that links this library (BLASius::override) leaves its standard
 * names as dynamic references. The loader binds them in scope order, so an
 * `LD_PRELOAD`ed provider, or a provider earlier on the link line, wins at zero
 * cost, and without one the call goes through dispatch. That is also why the
 * forwarders are exported and weak: they exist to be overridden. Built
 * -fno-plt, so the hop into libblasius is one jump through the GOT.
 *
 * There is no unsuffixed-ILP64 variant: an object that needs one links
 * BLASius::compat64 instead.
 */
#include "forwarder.h"

/**
 * @brief Symbol strength of the forwarders: one macro, so the decision is one edit.
 *
 * Weak is the ELF answer and the default everywhere.
 *
 * Mach-O keeps weak too. There, -DBLASIUS_OVERRIDE_MACHO_STRONG makes them strong,
 * which has not been tested (ADR 0002 has the trade-off).
 */
#if defined(__APPLE__) && defined(BLASIUS_OVERRIDE_MACHO_STRONG)
#define BLASIUS_OVERRIDE_FWD __attribute__((visibility("default")))
#else
#define BLASIUS_OVERRIDE_FWD __attribute__((weak, visibility("default")))
#endif

/** @brief The tables' entry macro, here one exported weak forwarder per entry and set. */
#define BL_FN(ret, name, params, args) BLASIUS_FWD_ENTRY(BLASIUS_OVERRIDE_FWD, ret, name, params, args)

#undef BLASIUS_FWD_SET
#define BLASIUS_FWD_SET BLASIUS_FWD_SET_LP64
#include "forwarder_set.h"
/* X-macro tables: they expand forwarder_set.h's BL_FN, so they stay after it. */
#include "blasius/cblas_functions.inc"
#include "blasius/lapacke_functions.inc"

#undef BLASIUS_FWD_SET
#define BLASIUS_FWD_SET BLASIUS_FWD_SET_SUFFIX
#include "forwarder_set.h"
/* X-macro tables: they expand forwarder_set.h's BL_FN, so they stay after it. */
#include "blasius/cblas_functions.inc"
#include "blasius/lapacke_functions.inc"
