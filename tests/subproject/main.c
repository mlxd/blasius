/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file main.c
 * @brief The parent's executable (tests/subproject/CMakeLists.txt): one routine through the Shipped
 *        baseline, with BLASIUS_CONFIG unset so no user configuration changes the choice.
 */
#include <stdio.h>

#include <blasius/blasius.h>

int main(void) {
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    const double got = cblas_ddot(3, x, 1, y, 1);
    printf("subproject parent: ddot = %.1f\n", got);
    if (got != 32.0) { return 1; }
    printf("subproject parent: ok\n");
    return 0;
}
