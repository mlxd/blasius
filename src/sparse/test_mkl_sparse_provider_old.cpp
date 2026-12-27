// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_mkl_sparse_provider_old.cpp
 * @brief Makes the stand-in MKL say that it is oneMKL 2024.0, whose sparse results the Adapter does not trust.
 */
#include "mkl_sparse_abi.hpp"

using blasius::sparse::MklVersion;

extern "C" void MKL_Get_Version(MklVersion* version);
extern "C" void MKL_Get_Version(MklVersion* version) {
    *version = {.major = 2024, .minor = 0, .update = 0, .status = "", .build = "", .processor = "", .platform = ""};
}
