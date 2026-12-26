// SPDX-License-Identifier: Apache-2.0
/**
 * @file cublas.hpp
 * @brief What libblasius_gpu knows about cuBLAS: names, signatures, enum values and status numbers.
 *
 * cuBLAS is opened at run time and BLASius builds without a CUDA toolkit, so its C ABI is stated
 * here in our own words. Its routines follow CBLAS by one rule: a handle comes first, there is no
 * layout, a scalar is passed by address, and the names are `cublasDgemm_v2` and, with 64-bit
 * integers, `cublasDgemm_v2_64` (since cuBLAS 12). So one template per routine gives the signature
 * for every datatype and both widths. Where the vendor's header is installed, the
 * `gpu.vendor_abi` test compares all of this with it.
 */
#ifndef BLASIUS_GPU_CUBLAS_HPP
#define BLASIUS_GPU_CUBLAS_HPP

#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>

#include "blasius/blasius_status.h"
#include "blasius/blasius_types.h"

namespace blasius::gpu::cublas {

/** @brief `cublasCreate_v2`: a handle (`cublasHandle_t`) on the current CUDA context. */
using Create = int (*)(void** handle);
/** @brief `cublasDestroy_v2`. It waits for the device. */
using Destroy = int (*)(void* handle);
/** @brief `cublasSetStream_v2`: the stream is a `CUstream`, or null for the default stream. */
using SetStream = int (*)(void* handle, void* stream);

/** @brief `gemm` for datatype T and integer type I. */
template <class T, class I>
using Gemm = int (*)(void* handle, int transa, int transb, I m, I n, I k, const T* alpha, const T* a, I lda, const T* b, I ldb,
                     const T* beta, T* c, I ldc);
/** @brief `trsm` for datatype T and integer type I. */
template <class T, class I>
using Trsm = int (*)(void* handle, int side, int fill, int trans, int diag, I m, I n, const T* alpha, const T* a, I lda, T* b, I ldb);
/** @brief `gemv` for datatype T and integer type I. */
template <class T, class I>
using Gemv = int (*)(void* handle, int trans, I m, I n, const T* alpha, const T* a, I lda, const T* x, I incx, const T* beta, T* y, I incy);

/**
 * @brief The exported name of a routine.
 * @tparam T    The datatype, which gives the letter.
 * @param  stem The BLAS name without its letter, e.g. "gemm".
 * @param  wide The spelling with 64-bit integers.
 */
template <class T>
[[nodiscard]] constexpr std::string routineName(std::string_view stem, bool wide) {
    std::string name = "cublas";
    if constexpr (std::is_same_v<T, float>) {
        name += 'S';
    } else if constexpr (std::is_same_v<T, double>) {
        name += 'D';
    } else if constexpr (std::is_same_v<T, abi::complex_float>) {
        name += 'C';
    } else {
        static_assert(std::is_same_v<T, abi::complex_double>);
        name += 'Z';
    }
    name += stem;
    name += wide ? "_v2_64" : "_v2";
    return name;
}

/**
 * @brief A scalar at an address cuBLAS may read it from.
 *
 * CUDA's double-precision complex type is aligned to 16 bytes, C's and ours to 8.
 */
template <class T>
struct alignas(16) Scalar {
    T value; /**< The scalar. */
};

/** @brief `cublasOperation_t` for a CBLAS transpose value (111 to 113). */
[[nodiscard]] constexpr int operation(int trans) noexcept { return trans - 111; }
/** @brief `cublasFillMode_t` for a CBLAS triangle value: lower (122) is 0, upper (121) is 1. */
[[nodiscard]] constexpr int fillMode(int uplo) noexcept { return 122 - uplo; }
/** @brief `cublasDiagType_t` for a CBLAS diagonal value (131, 132). */
[[nodiscard]] constexpr int diagType(int diag) noexcept { return diag - 131; }
/** @brief `cublasSideMode_t` for a CBLAS side value (141, 142). */
[[nodiscard]] constexpr int sideMode(int side) noexcept { return side - 141; }

constexpr int kSuccess = 0;       /**< `CUBLAS_STATUS_SUCCESS` */
constexpr int kInvalidValue = 7;  /**< `CUBLAS_STATUS_INVALID_VALUE` */
constexpr int kArchMismatch = 8;  /**< `CUBLAS_STATUS_ARCH_MISMATCH`: the GPU lacks a feature, such as double precision */
constexpr int kNotSupported = 15; /**< `CUBLAS_STATUS_NOT_SUPPORTED` */

/** @brief The BLASius status for a `cublasStatus_t`. */
[[nodiscard]] constexpr blasius_status toStatus(int code) noexcept {
    switch (code) {
        case kSuccess: return BLASIUS_STATUS_OK;
        case kInvalidValue: return BLASIUS_STATUS_BAD_VALUE;
        case kArchMismatch:
        case kNotSupported: return BLASIUS_STATUS_UNSUPPORTED;
        default: return BLASIUS_STATUS_PROVIDER_FAILURE;
    }
}

} // namespace blasius::gpu::cublas

#endif // BLASIUS_GPU_CUBLAS_HPP
