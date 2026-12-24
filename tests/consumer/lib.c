/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file lib.c
 * @brief Installed-package Consumer, shared-library form: a library that calls one libblasius export.
 *
 * Built by tests/consumer/CMakeLists.txt with CONSUMER_MODE=sharedlib.
 */
#include <blasius/blasius.h>

__attribute__((visibility("default"))) const char* consumer_version(void) { return blasius_version(); }
