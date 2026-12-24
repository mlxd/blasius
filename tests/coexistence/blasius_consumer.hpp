// SPDX-License-Identifier: Apache-2.0
/**
 * @file blasius_consumer.hpp
 * @brief What the coexistence driver calls in the BLASius Consumer.
 *
 * The driver opens the Consumer with dlopen, because when libblasius enters the
 * process is what the tests vary. So it reaches everything through one function,
 * `coexist_blasius_consumer`, which returns this table.
 */
#pragma once

namespace coexist {

/** @brief One 2 by 2 column-major product C = A * B. */
using ProductFn = void (*)(const double* a, const double* b, double* c);

/** @brief The BLASius Consumer's operations; `ilp64` picks the Slot. */
struct BlasiusConsumer {
    ProductFn cblas[2];   /**< blasius_cblas_dgemm and blasius_cblas_dgemm_64. */
    ProductFn fortran[2]; /**< blasius_dgemm_ and blasius_dgemm_64_; null where BLASius has no Fortran names. */
    /** Swap to the library at `path` whose names end in `suffix`, and load it if the Slot was not in use yet; the status's name, "ok"
     * included. */
    const char* (*swapTo)(bool ilp64, const char* path, const char* suffix);
    /** The same for a provider word. */
    const char* (*swapToWord)(bool ilp64, const char* word);
    /** The Active provider's library, or "" with none. Valid until the next call. */
    const char* (*provider)(bool ilp64);
    /** Solve an n by n system in place with LAPACKE_dgesv; `info`. */
    long long (*dgesv)(bool ilp64, int n, double* a, double* b);
    /** Eigenvalues and eigenvectors of a symmetric matrix with LAPACKE_dsyevd; `info`. */
    long long (*dsyevd)(bool ilp64, int n, double* a, double* w);
};

/** @brief Type of the Consumer's one exported function, `coexist_blasius_consumer`. */
using BlasiusConsumerFn = const BlasiusConsumer* (*)();

} // namespace coexist
