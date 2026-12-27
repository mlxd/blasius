// SPDX-License-Identifier: Apache-2.0
/**
 * @file mkl_sparse_abi.hpp
 * @brief The structs of oneMKL's C interface that the sparse Adapter uses, declared here so that building
 *        BLASius needs no MKL headers.
 *
 * The stand-in MKL of the tests takes them from here too. So Clang's function-type check (UBSan `function`)
 * compares the Adapter's calls with functions of the same types.
 */
#ifndef BLASIUS_SPARSE_MKL_SPARSE_ABI_HPP
#define BLASIUS_SPARSE_MKL_SPARSE_ABI_HPP

namespace blasius::sparse {

/** @brief `struct matrix_descr`: matrix type, fill mode and diagonal type. */
struct MklMatrixDescr {
    int type;
    int mode;
    int diag;
};

/** @brief `MKLVersion`, which MKL_Get_Version fills in. */
struct MklVersion {
    int major;
    int minor;
    int update; /**< the 1 of 2024.1 */
    const char* status;
    const char* build;
    const char* processor;
    const char* platform;
};

} // namespace blasius::sparse

#endif // BLASIUS_SPARSE_MKL_SPARSE_ABI_HPP
