/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file mid.c
 * @brief The intermediate static library's own code (consumer/CMakeLists.txt).
 */
#define BLASIUS_PREFIXED
#include "blasius/blasius.h"

double mid_ddot3(void) {
    static const double ones[3] = {1.0, 1.0, 1.0};
    return blasius_cblas_ddot(3, ones, 1, ones, 1);
}
