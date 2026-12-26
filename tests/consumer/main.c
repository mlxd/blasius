/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file main.c
 * @brief Installed-package Consumer: find_package(BLASius) found the right version.
 *
 * Built by tests/consumer/CMakeLists.txt (driven by tests/package_check.cmake);
 * exits 0 when blasius_version() is the version the package claims.
 */
#include <stdio.h>
#include <string.h>

#include <blasius/blasius.h>

int main(void) {
    const char* v = blasius_version();
    printf("blasius_version %s\n", v);
    return strcmp(v, CONSUMER_EXPECTED_VERSION) == 0 ? 0 : 1;
}
