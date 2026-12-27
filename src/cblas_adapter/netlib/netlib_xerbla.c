// SPDX-License-Identifier: Apache-2.0
/**
 * @file netlib_xerbla.c
 * @brief Test only: netlib_shim.cpp's call of the harness's error handler, a variadic C function.
 */
#ifdef BLASIUS_NETLIB_ILP64
typedef long long Int;
#else
typedef int Int;
#endif

/** @brief The harness's error handler (c_xerbla.c); weak, since the level 1 drivers have none. */
extern __attribute__((weak)) void cblas_xerbla(Int info, const char* rout, const char* form, ...);

/** @brief Report argument number @p info of @p rout, if there is a handler. */
extern void netlib_shim_xerbla(Int info, const char* rout) {
    if (cblas_xerbla) { cblas_xerbla(info, rout, ""); }
}
