/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file no_provider.c
 * @brief Calls cblas_ddot at the width named on the command line.
 *
 * no_provider_check.cmake runs it against a libblasius with no provider to
 * find, so the call logs why and aborts.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <blasius/blasius.h>

#include "../blasius_test_nocore.h"

int main(int argc, char** argv) {
    const double x[2] = {1.0, 2.0};
    double r = 0.0;
    if (argc != 2) { return 2; }
    blasius_test_no_core_dumps();
    if (strcmp(argv[1], "ilp64") == 0) {
        r = blasius_cblas_ddot_64(2, x, 1, x, 1);
    } else {
        r = blasius_cblas_ddot(2, x, 1, x, 1);
    }
    printf("served: %g\n", r);
    return 0;
}
