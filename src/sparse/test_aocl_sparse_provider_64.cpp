// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_aocl_sparse_provider_64.cpp
 * @brief The stand-in AOCL-Sparse in its ILP64 build (test_aocl_sparse_provider.hpp).
 */
#include <cstdint>

using aoclsparse_int = std::int64_t; // NOLINT(readability-identifier-naming): the library's name for it

#include "test_aocl_sparse_provider.hpp"
