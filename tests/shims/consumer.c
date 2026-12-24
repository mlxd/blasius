/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file consumer.c
 * @brief A shared object linked by the linker name (-lblasius) or by full path: it references one
 *        libblasius export.
 *
 * Declared by hand: this test is about the link, not the headers.
 */

/** @brief libblasius's version string, declared by hand. */
const char* blasius_version(void);
const char* consumer_call(void) { return blasius_version(); }
