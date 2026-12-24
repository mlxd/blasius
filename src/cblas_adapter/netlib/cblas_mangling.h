/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file cblas_mangling.h
 * @brief The Fortran name mangling netlib's CBLAS test drivers are built with (cblas_test.h
 *        includes it; upstream generates it from cblas_mangling_with_flags.h.in): lower case with a
 *        trailing underscore, as gfortran and Flang mangle by default.
 */
#ifndef BLASIUS_CBLAS_ADAPTER_NETLIB_CBLAS_MANGLING_H
#define BLASIUS_CBLAS_ADAPTER_NETLIB_CBLAS_MANGLING_H

/** @brief The Fortran symbol of routine @p lcname: lower case plus `_` (@p UCNAME is unused). */
#define F77_GLOBAL(lcname, UCNAME) lcname##_

#endif /* BLASIUS_CBLAS_ADAPTER_NETLIB_CBLAS_MANGLING_H */
