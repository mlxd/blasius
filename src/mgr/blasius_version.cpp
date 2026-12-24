// SPDX-License-Identifier: Apache-2.0
/**
 * @file blasius_version.cpp
 * @brief Library version, for diagnostics only. Nothing in BLASius checks it
 *        at run time; compatibility is carried by the SONAME.
 */
#include "blasius/blasius_export.h"
#include "build_config.hpp"

extern "C" {

/**
 * @brief Version string, "MAJOR.MINOR.PATCH".
 *
 * The pointer is static; never freed.
 */
BLASIUS_API const char* blasius_version(void) { return blasius::build::kVersion; }

} // extern "C"
