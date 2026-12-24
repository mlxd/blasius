/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file adapter_support.c
 * @brief Per-width pieces of the LAPACKE Adapter that BLASius supplies in place of netlib's, plus
 *        the table of routines the Adapter builds.
 *
 * Compiled once per width, like the netlib sources.
 */
#include "lapacke_utils.h"

/**
 * @brief LAPACKE_lsame without Fortran: whether two option characters match, ignoring ASCII case.
 *
 * netlib's LAPACKE_lsame calls Fortran lsame, which Accelerate does not ship
 * under its $NEWLAPACK names. Same contract: ASCII case-insensitive.
 */
lapack_logical API_SUFFIX(LAPACKE_lsame)(char ca, char cb) {
    const unsigned char a = (unsigned char)ca;
    const unsigned char b = (unsigned char)cb;
    const unsigned char ua = (a >= 'a' && a <= 'z') ? (unsigned char)(a - 'a' + 'A') : a;
    const unsigned char ub = (b >= 'a' && b <= 'z') ? (unsigned char)(b - 'a' + 'A') : b;
    return (lapack_logical)(ua == ub);
}

/** @brief LAPACKE_xerbla, reported through the BLASius logger instead of printf. */
void API_SUFFIX(LAPACKE_xerbla)(const char* name, lapack_int info) { blasius_lpk_xerbla(name, (long long)info); }

/** @brief One k_routines entry: `#name` keeps the netlib name; the bare name expands to the renamed one. */
#define BL_AR(name, deps) {#name, deps, (blasius_lpk_fn) & (name)},
/** @brief Every LAPACKE routine this width's Adapter builds (generated/routines.inc). */
static const struct blasius_lpk_routine k_routines[] = {
#include "generated/routines.inc"
};
#undef BL_AR

#ifdef LAPACK_ILP64
const struct blasius_lpk_routine* blasius_lpk_routines64(size_t* count) {
#else
const struct blasius_lpk_routine* blasius_lpk_routines32(size_t* count) {
#endif
    *count = sizeof(k_routines) / sizeof(k_routines[0]);
    return k_routines;
}
