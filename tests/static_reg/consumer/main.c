/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file main.c
 * @brief The executable of the out-of-tree Consumer (consumer/CMakeLists.txt).
 *
 * Run with BLASIUS_DENSE_LP64_PROVIDER=openblas: the fake (tag 4) must have
 * registered, so the call through `mid` dispatches to it.
 */
#include <stdio.h>
#include <string.h>

#include "blasius/blasius_runtime.h"

double mid_ddot3(void);

int main(void) {
    const double got = mid_ddot3();
    printf("ddot through mid: %.1f\n", got);
    if (got != 4003.0) { return 1; }
    static char buf[4096];
    blasius_slot_info info;
    if (blasius_get_slot_info(BLASIUS_DENSE_LP64, &info, buf, sizeof buf, NULL) != BLASIUS_STATUS_OK) { return 1; }
    if (info.binding != BLASIUS_BINDING_STATIC_LINK || strcmp(info.provider_name, "openblas") != 0) { return 1; }
    printf("consumer: ok\n");
    return 0;
}
