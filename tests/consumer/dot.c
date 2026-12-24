/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file dot.c
 * @brief Installed-package Consumer: source that says cblas_ddot must reference blasius_cblas_ddot.
 *
 * Built by tests/consumer/CMakeLists.txt (driven by tests/package_check.cmake)
 * against an installed BLASius; exits 0 when the dot product is right.
 */
#include <blasius/blasius.h>

int main(void) {
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    return cblas_ddot(3, x, 1, y, 1) == 32.0 ? 0 : 1;
}
