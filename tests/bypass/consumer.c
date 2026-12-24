/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file consumer.c
 * @brief A fake Consumer of BLASius, built once per reference kind (ADR 0002):
 *
 *   override  standard names, linked with libblasius_override
 *   direct    standard names, a provider ahead of BLASius::compat on the link line
 *   compat    standard names, settled by BLASius::compat at static link time
 *   prefixed  CONSUMER_PREFIXED_ONLY: only blasius_-prefixed names
 *
 * CONSUMER_LP64_ONLY leaves out the `_64` reference (the direct Consumer's
 * provider has no ILP64 names). Every kind also calls one prefixed stub, so it
 * keeps its DT_NEEDED on libblasius under --as-needed, as a real Consumer
 * would. The names are declared here rather than through a CBLAS header: the
 * point is the reference each object holds, not the header.
 */

/** @brief libblasius's prefixed ddot, declared by hand (see above). */
double blasius_cblas_ddot(const int n, const double* x, const int incx, const double* y, const int incy);

static const double kOnes[3] = {1.0, 1.0, 1.0};

/* Through BLASius whatever the kind: the Active LP64 provider's answer. */
double consumer_prefixed_ddot(void) { return blasius_cblas_ddot(3, kOnes, 1, kOnes, 1); }

#ifndef CONSUMER_PREFIXED_ONLY
double cblas_ddot(const int n, const double* x, const int incx, const double* y, const int incy);

/* What the Consumer's standard-name LP64 call reaches. */
double consumer_ddot(void) { return cblas_ddot(3, kOnes, 1, kOnes, 1); }

#ifndef CONSUMER_LP64_ONLY
double cblas_ddot_64(const long long n, const double* x, const long long incx, const double* y, const long long incy);

/* What the Consumer's standard-name ILP64 call reaches. */
double consumer_ddot64(void) { return cblas_ddot_64(3, kOnes, 1, kOnes, 1); }
#endif
#endif
