/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file pp_consumer.c
 * @brief A Consumer that links a provider directly: the provider is in its DT_NEEDED.
 */

/** @brief The provider's ddot, referenced by its standard name (the DT_NEEDED link). */
extern double cblas_ddot(long long n, const double* x, long long incx, const double* y, long long incy);

__attribute__((visibility("default"))) double pp_consumer_call(void) { return cblas_ddot(1, 0, 1, 0, 1); }
