/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file stock_lib.c
 * @brief An unchanged stock-header translation unit: the netlib cblas.h, the standard cblas_ddot
 *        name.
 *
 * What it binds to is decided entirely by the link line.
 */
#include <cblas.h>

double stock_ddot(void) {
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    return cblas_ddot(3, x, 1, y, 1);
}
