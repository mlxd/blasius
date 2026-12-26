/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file abi/gpu.hpp
 * @brief The GPU Surface of libblasius_gpu: BLAS on device memory, on a stream the caller owns.
 *
 * libblasius_gpu is a library of its own, beside libblasius and independent of
 * it. It is built only with the CMake option `BLASIUS_GPU`, and it is
 * experimental: anything here may change in any 0.x minor release. It serves
 * NVIDIA GPUs through cuBLAS. AMD and Intel GPUs are not supported yet.
 *
 * The routines are `gemm`, `trsm` and `gemv`, for the datatypes `s`, `d`, `c`
 * and `z` of BLAS. Why they are not CBLAS calls: docs/GPU_SPARSE.md; the
 * decisions behind the interface: ADR 0019.
 *
 * Contract:
 * - The provider is a cuBLAS library that the program names with
 *   blasius_gpu_set_provider(). Nothing is searched for or opened before that.
 * - A context is bound to one provider and one stream for its whole life.
 *   blasius_gpu_set_provider() changes the provider of later contexts only.
 * - The stream is the caller's: a `CUstream` or `cudaStream_t`, passed as
 *   `void*`. BLASius never creates, waits for or destroys one. It must outlive
 *   the context.
 * - The GPU is that of the CUDA context that is current on the calling thread
 *   when the context is created. The same CUDA context must be current in every
 *   later call with it.
 * - Matrices and vectors are in device memory. `alpha` and `beta` are plain
 *   values. A call copies no matrix data and never runs on the CPU.
 * - A call returns when its work is queued on the stream. Read the output after
 *   synchronising the stream. An error during execution shows up there, not in
 *   the status of the call.
 * - A routine the provider lacks returns ::BLASIUS_STATUS_UNSUPPORTED.
 *   No other provider is tried.
 * - One context is used by one thread at a time. Any number of contexts may
 *   share a stream or a provider.
 *
 * Common arguments: `layout` and the flags are plain `int` with the CBLAS
 * values, so the enumerators of any `cblas.h` fit (`CblasColMajor` = 102,
 * `CblasNoTrans` = 111, ...). Sizes are `int64_t` whatever the provider takes:
 * if it has only 32-bit names, a size that does not fit returns
 * ::BLASIUS_STATUS_BAD_VALUE. As in CBLAS, a complex array is a `void` pointer
 * to pairs of `float` (`c`) or `double` (`z`), real part first.
 *
 * What the calls return:
 * - ::BLASIUS_STATUS_OK: the work is queued.
 * - ::BLASIUS_STATUS_BAD_VALUE: a null context, a flag that is not a CBLAS
 *   value, a size that is out of range, or an argument the provider rejects.
 * - ::BLASIUS_STATUS_UNSUPPORTED: the provider lacks the routine, the GPU lacks
 *   a feature it needs, or the layout would need a copy (row-major complex
 *   `gemv` with `CblasConjTrans`).
 * - ::BLASIUS_STATUS_PROVIDER_FAILURE: any other error from the provider.
 *   blasius_gpu_last_vendor_code() has its number.
 *
 * @code
 * // stream: a cudaStream_t of the program. a, b, c: n x n matrices in device memory.
 * blasius_gpu_context* ctx = NULL;
 * if (blasius_gpu_set_provider("libcublas.so.13") == BLASIUS_STATUS_OK
 *     && blasius_gpu_context_create(&ctx, stream) == BLASIUS_STATUS_OK) {
 *     blasius_gpu_dgemm(ctx, CblasColMajor, CblasNoTrans, CblasNoTrans, n, n, n, 1.0, a, n, b, n, 0.0, c, n);
 *     cudaStreamSynchronize(stream);
 *     blasius_gpu_context_destroy(ctx);
 * }
 * @endcode
 */
#ifndef BLASIUS_ABI_GPU_HPP
#define BLASIUS_ABI_GPU_HPP

#include <cstdint>

#include "../blasius_export.h"
#include "status.hpp"
#include "types.hpp"

// NOLINTNEXTLINE(modernize-concat-nested-namespaces): C++11, the floor for C++ readers of the C headers
namespace blasius {
namespace abi {
/** @brief The incomplete struct behind ::blasius_gpu_context; libblasius_gpu defines it. */
struct gpu_context_s;
/** @brief An opaque GPU context: one provider and one stream of the caller, bound together for life. */
using gpu_context = gpu_context_s;
} // namespace abi
} // namespace blasius

/**
 * @brief Choose the cuBLAS library that contexts created from now on use (a Swap).
 *
 * The library is opened and checked first. If that fails, the earlier choice
 * stays. Existing contexts keep their provider, so work in flight is not
 * disturbed and nothing waits. A library stays loaded for the life of the
 * process. Several versions of cuBLAS can be in use at the same time.
 *
 * May be called from any thread. Opening the library makes no device call.
 *
 * @param[in] library A path, or a name for the loader's search, such as
 *                    "libcublas.so.13". It has to be cuBLAS or a library with
 *                    its names: another vendor's is refused.
 * @retval BLASIUS_STATUS_OK                New contexts use this library.
 * @retval BLASIUS_STATUS_BAD_VALUE         `library` is NULL or empty.
 * @retval BLASIUS_STATUS_LIBRARY_NOT_FOUND It could not be opened. `dlerror()` has the reason.
 * @retval BLASIUS_STATUS_SYMBOL_NOT_FOUND  It opened, but it is not cuBLAS.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_set_provider(const char* library);

/**
 * @brief Create a context on the chosen provider and one stream of the caller.
 *
 * @param[out] ctx    Receives the context, or NULL on failure; release it with
 *                    blasius_gpu_context_destroy().
 * @param[in]  stream The caller's stream, borrowed for the life of the context;
 *                    NULL is the vendor's default stream.
 * @retval BLASIUS_STATUS_OK               Created.
 * @retval BLASIUS_STATUS_BAD_VALUE        `ctx` is NULL.
 * @retval BLASIUS_STATUS_NO_PROVIDER      No provider was chosen: call
 *                                         blasius_gpu_set_provider() first.
 * @retval BLASIUS_STATUS_PROVIDER_FAILURE The provider refused, for example
 *                                         because there is no usable GPU.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_context_create(::blasius::abi::gpu_context** ctx, void* stream);

/**
 * @brief Destroy a context.
 *
 * It may wait for the device: cuBLAS waits for all of its work there. The
 * stream stays open.
 *
 * @param[in] ctx The context; NULL is allowed and does nothing. It is gone
 *                afterwards, whatever the status is.
 * @return ::BLASIUS_STATUS_OK, or ::BLASIUS_STATUS_PROVIDER_FAILURE when the
 *         provider reported an error.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_context_destroy(::blasius::abi::gpu_context* ctx);

/**
 * @brief The provider's own error number for this thread's last call into libblasius_gpu.
 *
 * Every other function here sets it. For cuBLAS it is a `cublasStatus_t`.
 *
 * @return The number, or 0 when the provider reported no error or was not asked.
 */
extern "C" BLASIUS_API int blasius_gpu_last_vendor_code();

/**
 * @brief C = alpha op(A) op(B) + beta C, single-precision, on the device.
 * @param[in]     ctx    The context.
 * @param         layout 101 row-major or 102 column-major, for all three matrices.
 * @param         transa op(A): 111 A, 112 its transpose, 113 its conjugate transpose.
 * @param         transb op(B), likewise.
 * @param         m      The rows of op(A) and C.
 * @param         n      The columns of op(B) and C.
 * @param         k      The columns of op(A) and rows of op(B).
 * @param         alpha  The scalar on the product.
 * @param[in]     a      A, in device memory.
 * @param         lda    The leading dimension of A.
 * @param[in]     b      B, in device memory.
 * @param         ldb    The leading dimension of B.
 * @param         beta   The scalar on C. With 0, C is not read.
 * @param[in,out] c      C, in device memory; must not overlap A or B.
 * @param         ldc    The leading dimension of C.
 * @return The status, as in the file comment.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_sgemm(::blasius::abi::gpu_context* ctx, int layout, int transa, int transb,
                                                                std::int64_t m, std::int64_t n, std::int64_t k, float alpha, const float* a,
                                                                std::int64_t lda, const float* b, std::int64_t ldb, float beta, float* c,
                                                                std::int64_t ldc);

/**
 * @brief C = alpha op(A) op(B) + beta C, double-precision, on the device.
 * @param[in]     ctx    The context.
 * @param         layout 101 row-major or 102 column-major, for all three matrices.
 * @param         transa op(A): 111 A, 112 its transpose, 113 its conjugate transpose.
 * @param         transb op(B), likewise.
 * @param         m      The rows of op(A) and C.
 * @param         n      The columns of op(B) and C.
 * @param         k      The columns of op(A) and rows of op(B).
 * @param         alpha  The scalar on the product.
 * @param[in]     a      A, in device memory.
 * @param         lda    The leading dimension of A.
 * @param[in]     b      B, in device memory.
 * @param         ldb    The leading dimension of B.
 * @param         beta   The scalar on C. With 0, C is not read.
 * @param[in,out] c      C, in device memory; must not overlap A or B.
 * @param         ldc    The leading dimension of C.
 * @return The status, as in the file comment.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_dgemm(::blasius::abi::gpu_context* ctx, int layout, int transa, int transb,
                                                                std::int64_t m, std::int64_t n, std::int64_t k, double alpha,
                                                                const double* a, std::int64_t lda, const double* b, std::int64_t ldb,
                                                                double beta, double* c, std::int64_t ldc);

/**
 * @brief C = alpha op(A) op(B) + beta C, single-precision complex, on the device.
 * @param[in]     ctx    The context.
 * @param         layout 101 row-major or 102 column-major, for all three matrices.
 * @param         transa op(A): 111 A, 112 its transpose, 113 its conjugate transpose.
 * @param         transb op(B), likewise.
 * @param         m      The rows of op(A) and C.
 * @param         n      The columns of op(B) and C.
 * @param         k      The columns of op(A) and rows of op(B).
 * @param         alpha  The scalar on the product.
 * @param[in]     a      A, in device memory.
 * @param         lda    The leading dimension of A.
 * @param[in]     b      B, in device memory.
 * @param         ldb    The leading dimension of B.
 * @param         beta   The scalar on C. With 0, C is not read.
 * @param[in,out] c      C, in device memory; must not overlap A or B.
 * @param         ldc    The leading dimension of C.
 * @return The status, as in the file comment.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_cgemm(::blasius::abi::gpu_context* ctx, int layout, int transa, int transb,
                                                                std::int64_t m, std::int64_t n, std::int64_t k,
                                                                ::blasius::abi::complex_float alpha, const void* a, std::int64_t lda,
                                                                const void* b, std::int64_t ldb, ::blasius::abi::complex_float beta,
                                                                void* c, std::int64_t ldc);

/**
 * @brief C = alpha op(A) op(B) + beta C, double-precision complex, on the device.
 * @param[in]     ctx    The context.
 * @param         layout 101 row-major or 102 column-major, for all three matrices.
 * @param         transa op(A): 111 A, 112 its transpose, 113 its conjugate transpose.
 * @param         transb op(B), likewise.
 * @param         m      The rows of op(A) and C.
 * @param         n      The columns of op(B) and C.
 * @param         k      The columns of op(A) and rows of op(B).
 * @param         alpha  The scalar on the product.
 * @param[in]     a      A, in device memory.
 * @param         lda    The leading dimension of A.
 * @param[in]     b      B, in device memory.
 * @param         ldb    The leading dimension of B.
 * @param         beta   The scalar on C. With 0, C is not read.
 * @param[in,out] c      C, in device memory; must not overlap A or B.
 * @param         ldc    The leading dimension of C.
 * @return The status, as in the file comment.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_zgemm(::blasius::abi::gpu_context* ctx, int layout, int transa, int transb,
                                                                std::int64_t m, std::int64_t n, std::int64_t k,
                                                                ::blasius::abi::complex_double alpha, const void* a, std::int64_t lda,
                                                                const void* b, std::int64_t ldb, ::blasius::abi::complex_double beta,
                                                                void* c, std::int64_t ldc);

/**
 * @brief Solve op(A) X = alpha B or X op(A) = alpha B for a triangular A, single-precision, on the device.
 * @param[in]     ctx    The context.
 * @param         layout 101 row-major or 102 column-major, for both matrices.
 * @param         side   141 op(A) on the left of X, 142 on the right.
 * @param         uplo   121 A is upper triangular, 122 lower.
 * @param         transa op(A): 111 A, 112 its transpose, 113 its conjugate transpose.
 * @param         diag   131 A has any diagonal, 132 a unit diagonal, which is not read.
 * @param         m      The rows of B.
 * @param         n      The columns of B.
 * @param         alpha  The scalar on B.
 * @param[in]     a      A, in device memory: m x m on the left, n x n on the right.
 * @param         lda    The leading dimension of A.
 * @param[in,out] b      B on entry, X once the work is done; in device memory.
 * @param         ldb    The leading dimension of B.
 * @return The status, as in the file comment.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_strsm(::blasius::abi::gpu_context* ctx, int layout, int side, int uplo,
                                                                int transa, int diag, std::int64_t m, std::int64_t n, float alpha,
                                                                const float* a, std::int64_t lda, float* b, std::int64_t ldb);

/**
 * @brief Solve op(A) X = alpha B or X op(A) = alpha B for a triangular A, double-precision, on the device.
 * @param[in]     ctx    The context.
 * @param         layout 101 row-major or 102 column-major, for both matrices.
 * @param         side   141 op(A) on the left of X, 142 on the right.
 * @param         uplo   121 A is upper triangular, 122 lower.
 * @param         transa op(A): 111 A, 112 its transpose, 113 its conjugate transpose.
 * @param         diag   131 A has any diagonal, 132 a unit diagonal, which is not read.
 * @param         m      The rows of B.
 * @param         n      The columns of B.
 * @param         alpha  The scalar on B.
 * @param[in]     a      A, in device memory: m x m on the left, n x n on the right.
 * @param         lda    The leading dimension of A.
 * @param[in,out] b      B on entry, X once the work is done; in device memory.
 * @param         ldb    The leading dimension of B.
 * @return The status, as in the file comment.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_dtrsm(::blasius::abi::gpu_context* ctx, int layout, int side, int uplo,
                                                                int transa, int diag, std::int64_t m, std::int64_t n, double alpha,
                                                                const double* a, std::int64_t lda, double* b, std::int64_t ldb);

/**
 * @brief Solve op(A) X = alpha B or X op(A) = alpha B for a triangular A, single-precision complex, on the device.
 * @param[in]     ctx    The context.
 * @param         layout 101 row-major or 102 column-major, for both matrices.
 * @param         side   141 op(A) on the left of X, 142 on the right.
 * @param         uplo   121 A is upper triangular, 122 lower.
 * @param         transa op(A): 111 A, 112 its transpose, 113 its conjugate transpose.
 * @param         diag   131 A has any diagonal, 132 a unit diagonal, which is not read.
 * @param         m      The rows of B.
 * @param         n      The columns of B.
 * @param         alpha  The scalar on B.
 * @param[in]     a      A, in device memory: m x m on the left, n x n on the right.
 * @param         lda    The leading dimension of A.
 * @param[in,out] b      B on entry, X once the work is done; in device memory.
 * @param         ldb    The leading dimension of B.
 * @return The status, as in the file comment.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_ctrsm(::blasius::abi::gpu_context* ctx, int layout, int side, int uplo,
                                                                int transa, int diag, std::int64_t m, std::int64_t n,
                                                                ::blasius::abi::complex_float alpha, const void* a, std::int64_t lda,
                                                                void* b, std::int64_t ldb);

/**
 * @brief Solve op(A) X = alpha B or X op(A) = alpha B for a triangular A, double-precision complex, on the device.
 * @param[in]     ctx    The context.
 * @param         layout 101 row-major or 102 column-major, for both matrices.
 * @param         side   141 op(A) on the left of X, 142 on the right.
 * @param         uplo   121 A is upper triangular, 122 lower.
 * @param         transa op(A): 111 A, 112 its transpose, 113 its conjugate transpose.
 * @param         diag   131 A has any diagonal, 132 a unit diagonal, which is not read.
 * @param         m      The rows of B.
 * @param         n      The columns of B.
 * @param         alpha  The scalar on B.
 * @param[in]     a      A, in device memory: m x m on the left, n x n on the right.
 * @param         lda    The leading dimension of A.
 * @param[in,out] b      B on entry, X once the work is done; in device memory.
 * @param         ldb    The leading dimension of B.
 * @return The status, as in the file comment.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_ztrsm(::blasius::abi::gpu_context* ctx, int layout, int side, int uplo,
                                                                int transa, int diag, std::int64_t m, std::int64_t n,
                                                                ::blasius::abi::complex_double alpha, const void* a, std::int64_t lda,
                                                                void* b, std::int64_t ldb);

/**
 * @brief y = alpha op(A) x + beta y, single-precision, on the device.
 *
 * @param[in]     ctx    The context.
 * @param         layout 101 A is row-major, 102 column-major.
 * @param         transa op(A): 111 A, 112 its transpose, 113 its conjugate transpose.
 * @param         m      The rows of A.
 * @param         n      The columns of A.
 * @param         alpha  The scalar on the product.
 * @param[in]     a      A, in device memory.
 * @param         lda    The leading dimension of A.
 * @param[in]     x      x, in device memory.
 * @param         incx   The step between the elements of x; not 0.
 * @param         beta   The scalar on y. With 0, y is not read.
 * @param[in,out] y      y, in device memory; must not overlap A or x.
 * @param         incy   The step between the elements of y; not 0.
 * @return The status, as in the file comment.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_sgemv(::blasius::abi::gpu_context* ctx, int layout, int transa, std::int64_t m,
                                                                std::int64_t n, float alpha, const float* a, std::int64_t lda,
                                                                const float* x, std::int64_t incx, float beta, float* y, std::int64_t incy);

/**
 * @brief y = alpha op(A) x + beta y, double-precision, on the device.
 *
 * @param[in]     ctx    The context.
 * @param         layout 101 A is row-major, 102 column-major.
 * @param         transa op(A): 111 A, 112 its transpose, 113 its conjugate transpose.
 * @param         m      The rows of A.
 * @param         n      The columns of A.
 * @param         alpha  The scalar on the product.
 * @param[in]     a      A, in device memory.
 * @param         lda    The leading dimension of A.
 * @param[in]     x      x, in device memory.
 * @param         incx   The step between the elements of x; not 0.
 * @param         beta   The scalar on y. With 0, y is not read.
 * @param[in,out] y      y, in device memory; must not overlap A or x.
 * @param         incy   The step between the elements of y; not 0.
 * @return The status, as in the file comment.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_dgemv(::blasius::abi::gpu_context* ctx, int layout, int transa, std::int64_t m,
                                                                std::int64_t n, double alpha, const double* a, std::int64_t lda,
                                                                const double* x, std::int64_t incx, double beta, double* y,
                                                                std::int64_t incy);

/**
 * @brief y = alpha op(A) x + beta y, single-precision complex, on the device.
 *
 * A row-major A with `CblasConjTrans` returns ::BLASIUS_STATUS_UNSUPPORTED:
 * no flag of a column-major provider means the conjugate without the transpose.
 *
 * @param[in]     ctx    The context.
 * @param         layout 101 A is row-major, 102 column-major.
 * @param         transa op(A): 111 A, 112 its transpose, 113 its conjugate transpose.
 * @param         m      The rows of A.
 * @param         n      The columns of A.
 * @param         alpha  The scalar on the product.
 * @param[in]     a      A, in device memory.
 * @param         lda    The leading dimension of A.
 * @param[in]     x      x, in device memory.
 * @param         incx   The step between the elements of x; not 0.
 * @param         beta   The scalar on y. With 0, y is not read.
 * @param[in,out] y      y, in device memory; must not overlap A or x.
 * @param         incy   The step between the elements of y; not 0.
 * @return The status, as in the file comment.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_cgemv(::blasius::abi::gpu_context* ctx, int layout, int transa, std::int64_t m,
                                                                std::int64_t n, ::blasius::abi::complex_float alpha, const void* a,
                                                                std::int64_t lda, const void* x, std::int64_t incx,
                                                                ::blasius::abi::complex_float beta, void* y, std::int64_t incy);

/**
 * @brief y = alpha op(A) x + beta y, double-precision complex, on the device.
 *
 * A row-major A with `CblasConjTrans` returns ::BLASIUS_STATUS_UNSUPPORTED:
 * no flag of a column-major provider means the conjugate without the transpose.
 *
 * @param[in]     ctx    The context.
 * @param         layout 101 A is row-major, 102 column-major.
 * @param         transa op(A): 111 A, 112 its transpose, 113 its conjugate transpose.
 * @param         m      The rows of A.
 * @param         n      The columns of A.
 * @param         alpha  The scalar on the product.
 * @param[in]     a      A, in device memory.
 * @param         lda    The leading dimension of A.
 * @param[in]     x      x, in device memory.
 * @param         incx   The step between the elements of x; not 0.
 * @param         beta   The scalar on y. With 0, y is not read.
 * @param[in,out] y      y, in device memory; must not overlap A or x.
 * @param         incy   The step between the elements of y; not 0.
 * @return The status, as in the file comment.
 */
extern "C" BLASIUS_API ::blasius::abi::status blasius_gpu_zgemv(::blasius::abi::gpu_context* ctx, int layout, int transa, std::int64_t m,
                                                                std::int64_t n, ::blasius::abi::complex_double alpha, const void* a,
                                                                std::int64_t lda, const void* x, std::int64_t incx,
                                                                ::blasius::abi::complex_double beta, void* y, std::int64_t incy);

#endif /* BLASIUS_ABI_GPU_HPP */
