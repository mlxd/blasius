/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file link_stub.c
 * @brief What plain_consumer.c is linked against instead of the other library.
 *
 * Built once per other library under that library's soname, it gives the Consumer
 * the DT_NEEDED entry a distribution's package has, without the other library
 * installed on the build machine. It is never loaded: the loader finds the soname
 * already in the process.
 */
#include <stdlib.h>

/** @brief Never called. */
void dgemm_(void);
void dgemm_(void) { abort(); }

/** @brief Never called. */
void cblas_dgemm(void);
void cblas_dgemm(void) { abort(); }
