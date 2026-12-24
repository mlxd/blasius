/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file app_lib.c
 * @brief Runs the checks through consumer_lib: `app_lib first` or `app_lib gap`.
 */

/** @brief consumer_lib's entry into the checks of checks.c for @p mode; 0 on success. */
int consumer_embedded_checks(const char* mode);

int main(int argc, char** argv) { return consumer_embedded_checks(argc > 1 ? argv[1] : "first"); }
