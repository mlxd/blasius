/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file lib_compat.c
 * @brief Standard names through BLASius::compat.
 *
 * With a static libblasius the library must still export neither the
 * trampolines nor any BLASius symbol.
 */
#define BLASIUS_COMPAT
#include <blasius/blasius.h>

__attribute__((visibility("default"))) double consumer_ddot(void) {
    const double x[2] = {1.0, 2.0};
    return cblas_ddot(2, x, 1, x, 1);
}
