/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file app.c
 * @brief `app first` or `app gap`: see checks.c.
 */

/** @brief The checks of checks.c for @p mode ("first" or "gap"); 0 on success. */
int embedded_checks(const char* mode);

int main(int argc, char** argv) { return embedded_checks(argc > 1 ? argv[1] : "first"); }
