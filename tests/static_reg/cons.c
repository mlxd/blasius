/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file cons.c
 * @brief A shared Consumer that carries a statically linked provider (fake OpenBLAS, tag 3) and its
 *        registration object.
 *
 * Its only code of its own is this function; the registration object's
 * constructor does the rest.
 */

/** @brief The Consumer's own symbol; returns its tag, 3. */
int static_cons_marker(void) { return 3; }
