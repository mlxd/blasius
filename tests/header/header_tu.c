/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file header_tu.c
 * @brief One translation unit, compiled and run by check_header_matrix.py as C and as C++ in every
 *        blasius.h switch combination.
 *
 * It is not built by CMake.
 *
 *   -DSTOCK_FIRST / -DSTOCK_LAST   include a stock <cblas.h> + <lapacke.h>
 *                                  before / after blasius.h
 *   -DCALL=<name>                  the ddot spelling to call
 *   -DLCALL=<name>                 the LAPACKE_dgesv spelling to call
 *   -DIDX=<type>                   the index type those two must take
 *                                  (blasius_int or blasius_int64); the
 *                                  function-pointer assignments below fail to
 *                                  compile if the header declares anything else
 *   -DEXPECT_DDOT=<n>              the sentinel fake_blasius.c returns for the
 *                                  symbol the call is meant to bind to
 *   -DEXPECT_LAPACKE=<n>           likewise for LAPACKE_dgesv
 *   -DPTR_CHECK=<type>             ipiv's element type must be this exact type
 *                                  (BLASIUS_INT64=long long rows)
 *   -DIDAMAX_CALL=<name>           call the i?amax spelling too, expecting the
 *                                  fake's sentinel
 */
#if defined(STOCK_FIRST)
#include <cblas.h>
#include <lapacke.h>
#endif

#include "blasius/blasius.h"

#if defined(STOCK_LAST)
#include <cblas.h>
#include <lapacke.h>
#endif

#if defined(STOCK_FIRST) || defined(STOCK_LAST)
/* Stock names stay usable beside the prefixed ones. */
static const int kRowMajor = CblasRowMajor;
static const int kLapackRowMajor = LAPACK_ROW_MAJOR;
#else
static const int kRowMajor = 101;
static const int kLapackRowMajor = 101;
#endif

typedef double (*ddot_fn)(IDX, const double*, IDX, const double*, IDX);
typedef IDX (*dgesv_fn)(int, IDX, IDX, double*, IDX, IDX*, double*, IDX);

#ifdef PTR_CHECK
static void takes_ptr(PTR_CHECK* p) { (void)p; }
#endif

int main(void) {
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    double a[4] = {2.0, 1.0, 1.0, 3.0};
    double b[2] = {3.0, 5.0};
    IDX ipiv[2] = {0, 0};
    int bad = 0;

    /* Assigning the source spelling to a pointer of the expected type is the
     * width check: it fails to compile on a mismatch. */
    ddot_fn dot = CALL;
    dgesv_fn gesv = LCALL;
    /* A call through the name and an address-taken reference bind the same. */
    if (dot(3, x, 1, y, 1) != (double)EXPECT_DDOT) { bad |= 1; }
    if (CALL(3, x, 1, y, 1) != (double)EXPECT_DDOT) { bad |= 2; }
    if (gesv(kLapackRowMajor, 2, 1, a, 2, ipiv, b, 1) != (IDX)EXPECT_LAPACKE) { bad |= 4; }
    if (LCALL(kLapackRowMajor, 2, 1, a, 2, ipiv, b, 1) != (IDX)EXPECT_LAPACKE) { bad |= 8; }
#ifdef IDAMAX_CALL
    if (IDAMAX_CALL(3, x, 1) != (size_t)EXPECT_DDOT) { bad |= 16; }
#endif
#ifdef PTR_CHECK
    takes_ptr(ipiv);
#endif
    (void)kRowMajor;
    return bad;
}
