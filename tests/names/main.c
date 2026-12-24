/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file main.c
 * @brief The application of the standard-name tests (ADR 0002): calls the stock-header object and prints its result.
 *
 * stock_lib.c holds the standard-name references; tests/names/CMakeLists.txt
 * links this one main into each binding way (compat, override, redirect,
 * objcopy, Bypass) and tests/names_check.cmake checks the output.
 */
#include <stdio.h>

double stock_ddot(void);

int main(void) {
    printf("ddot=%g\n", stock_ddot());
    return 0;
}
