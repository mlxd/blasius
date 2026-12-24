/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file lib.c
 * @brief A shared library that links BLASius privately: it exports only this.
 */

/** @brief The checks of checks.c for @p mode, linked into this library. */
int embedded_checks(const char* mode);

__attribute__((visibility("default"))) int consumer_embedded_checks(const char* mode) { return embedded_checks(mode); }
