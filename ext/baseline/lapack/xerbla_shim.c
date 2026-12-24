/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file xerbla_shim.c
 * @brief Test shim for the LAPACK gate: route the baseline's error handler to the driver's own
 *        xerbla_.
 *
 * The reference drivers replace XERBLA to check the error exits of every
 * routine they call. The baseline's XERBLA is internal (localized, ADR 0006),
 * so a driver's replacement would never run. The baseline exports OpenBLAS's
 * handler hook instead; the shim registers a handler that calls the driver's
 * xerbla_ with the width's integer type.
 *
 * Built with -DBLASINT=<the width's C integer> and
 * -DSET_XERBLA=<the baseline's prefixed openblas_set_xerbla>.
 */

#include <stddef.h>

/** @brief OpenBLAS's xerbla handler type: routine name, INFO, hidden name length. */
typedef void (*xerbla_handler)(const char *, const BLASINT *, size_t);

/** @brief The baseline's prefixed openblas_set_xerbla: installs a handler and returns the previous one. */
extern xerbla_handler SET_XERBLA(xerbla_handler);
/** @brief The driver's XERBLA(SRNAME, INFO), Fortran style: hidden character length. */
extern void xerbla_(const char *, BLASINT *, size_t);

/** @brief The handler: pass the error on to the driver's xerbla_ (INFO copied, since xerbla_ takes it non-const). */
static void forward(const char *name, const BLASINT *info, size_t length)
{
    BLASINT value = *info;
    xerbla_(name, &value, length);
}

/** @brief Install forward() before the driver's PROGRAM runs. */
__attribute__((constructor)) static void register_handler(void)
{
    SET_XERBLA(forward);
}

/**
 * @brief LSAMEN substitute.
 *
 * OpenBLAS 0.3.34's C_LAPACK lsamen.c initialises the two string lengths to 0 (it drops the hidden
 * Fortran length arguments), so the baseline's lsamen_ is false for every input and the drivers
 * recognise no test path. The gate supplies a correct one for the drivers; see known_broken.txt and
 * the probe test that tells when upstream is fixed.
 */
BLASINT lsamen_(const BLASINT *n, const char *ca, const char *cb, size_t la, size_t lb)
{
    if ((size_t)*n > la || (size_t)*n > lb) {
        return 0;
    }
    for (BLASINT i = 0; i < *n; i++) {
        char a = ca[i], b = cb[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) {
            return 0;
        }
    }
    return 1;
}
