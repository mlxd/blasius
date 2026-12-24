/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file coverage_provider.c
 * @brief Coverage fixture provider (LP64, prefix `fxc_`): every dispatched dense routine of the
 *        generated tables except cblas_drotmg and LAPACKE_dgesv, so its coverage report lists
 *        exactly those two Gaps.
 *
 * The Gap fixture's baseline role (src/mgr/test_gap_provider.c, prefix `fxb_`)
 * serves both.
 *
 * Only the symbols matter: coverage and Swap prepare look names up and never
 * call them, so each is an empty function. LAPACKE_set_nancheck and
 * LAPACKE_get_nancheck are left out too: BLASius serves them itself, and
 * prepare would call a provider's LAPACKE_set_nancheck with an argument.
 */

/* Renamed away, so the table below defines no fxc_ symbol for them. */
#define cblas_drotmg         fxc_excluded_cblas_drotmg
#define LAPACKE_dgesv        fxc_excluded_LAPACKE_dgesv
#define LAPACKE_set_nancheck fxc_excluded_LAPACKE_set_nancheck
#define LAPACKE_get_nancheck fxc_excluded_LAPACKE_get_nancheck

#define FXC_CAT_(a, b)       a##b
#define FXC_CAT(a, b)        FXC_CAT_(a, b)
#define FXC_DEF_(sym) \
    void sym(void) {}
#define FXC_DEF(name) FXC_DEF_(FXC_CAT(fxc_, name))

/* `name` is expanded before FXC_DEF sees it, so the renames above apply. */
#define BL_FN(ret, name, params, args) FXC_DEF(name)
#include "blasius/cblas_functions.inc"
#include "blasius/lapacke_functions.inc"
#undef BL_FN
