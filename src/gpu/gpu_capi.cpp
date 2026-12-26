// SPDX-License-Identifier: Apache-2.0
/**
 * @file gpu_capi.cpp
 * @brief libblasius_gpu: the C API of blasius_gpu.h over cuBLAS libraries opened at run time.
 *
 * A provider is one opened library and the entry points found in it. The process has one current
 * provider, which blasius_gpu_set_provider() changes (a Swap); a context takes it when it is
 * created and keeps it, with a vendor handle of its own that is bound to the caller's stream.
 * Providers are never closed, so a context's provider outlives it, and a Swap has nothing to wait
 * for (ADR 0019; the same rule as sparse matrices, ADR 0009).
 *
 * A routine call checks the flags, turns a row-major call into the column-major one that means the
 * same, and calls the provider. Every other argument check is the vendor's.
 */
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <new>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

#include "blasius/blasius_gpu.h"
#include "cublas.hpp"
#include "dl.hpp"

namespace blasius::gpu {
namespace {

namespace dl = blasius::detail::dl;

/** @brief One routine of one datatype under its two names; null where the library lacks one. */
template <template <class, class> class Signature, class T>
struct Routine {
    Signature<T, std::int64_t> wide{nullptr};   /**< with 64-bit integers */
    Signature<T, std::int32_t> narrow{nullptr}; /**< with 32-bit integers */
};

/** @brief The routines of one datatype. */
template <class T>
struct Routines {
    Routine<cublas::Gemm, T> gemm;
    Routine<cublas::Trsm, T> trsm;
    Routine<cublas::Gemv, T> gemv;
};

/** @brief An opened cuBLAS library. Immutable once published, and kept for the life of the process. */
struct Provider {
    dl::Handle library{nullptr};
    cublas::Create create{nullptr};
    cublas::Destroy destroy{nullptr};
    cublas::SetStream set_stream{nullptr};
    std::tuple<Routines<float>, Routines<double>, Routines<abi::complex_float>, Routines<abi::complex_double>> routines;
    const Provider* next{nullptr}; /**< the provider opened before this one */
};

/** @brief The provider of new contexts; null until a program chooses one. */
std::atomic<const Provider*> g_current{nullptr};
/** @brief Every provider opened so far, newest first. Guarded by g_swap. Never freed: contexts point into it. */
const Provider* g_opened{nullptr};
/** @brief Held by a Swap. */
std::mutex g_swap;
/** @brief What blasius_gpu_last_vendor_code() returns. */
thread_local int t_vendor_code{0};

/** @brief Record the vendor's answer for blasius_gpu_last_vendor_code() and translate it. */
blasius_status answer(int code) noexcept {
    t_vendor_code = code;
    return cublas::toStatus(code);
}

/** @brief Set `entry` to the symbol `name`, or to null. */
template <class F>
void find(dl::Handle library, const char* name, F& entry) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): dlsym returns a function's address as void*
    entry = reinterpret_cast<F>(dl::sym(library, name));
}

/** @brief Look up both names of a routine. */
template <template <class, class> class Signature, class T>
void findRoutine(dl::Handle library, std::string_view stem, Routine<Signature, T>& routine) {
    find(library, cublas::routineName<T>(stem, true).c_str(), routine.wide);
    find(library, cublas::routineName<T>(stem, false).c_str(), routine.narrow);
}

/** @brief Look up the routines of one datatype. */
template <class T>
void findRoutines(dl::Handle library, Routines<T>& routines) {
    findRoutine(library, "gemm", routines.gemm);
    findRoutine(library, "trsm", routines.trsm);
    findRoutine(library, "gemv", routines.gemv);
}

/** @brief blasius_gpu_set_provider() after the argument check; may throw `std::bad_alloc`. */
blasius_status swap(const char* path) {
    const std::scoped_lock lock{g_swap};
    const dl::Handle library = dl::open(path, RTLD_NOW | RTLD_LOCAL);
    if (library == nullptr) { return BLASIUS_STATUS_LIBRARY_NOT_FOUND; }
    // Closes the handle of a refused library, and the second handle of one that is open already.
    std::unique_ptr<void, decltype([](void* handle) { dl::close(handle); })> opened{library};

    for (const Provider* p = g_opened; p != nullptr; p = p->next) {
        if (p->library == library) {
            g_current.store(p, std::memory_order_release);
            return BLASIUS_STATUS_OK;
        }
    }

    auto provider = std::make_unique<Provider>();
    provider->library = library;
    find(library, "cublasCreate_v2", provider->create);
    find(library, "cublasDestroy_v2", provider->destroy);
    find(library, "cublasSetStream_v2", provider->set_stream);
    if (provider->create == nullptr || provider->destroy == nullptr || provider->set_stream == nullptr) {
        return BLASIUS_STATUS_SYMBOL_NOT_FOUND;
    }
    std::apply([&](auto&... routines) { (findRoutines(library, routines), ...); }, provider->routines);

    provider->next = g_opened;
    g_opened = provider.release();
    // The list keeps this handle open for good.
    [[maybe_unused]] const dl::Handle kept = opened.release();
    g_current.store(g_opened, std::memory_order_release);
    return BLASIUS_STATUS_OK;
}

} // namespace
} // namespace blasius::gpu

/** @brief A context: the provider it was created on, and that provider's handle, bound to the caller's stream. */
struct blasius::abi::gpu_context_s {
    const blasius::gpu::Provider* provider;
    void* handle{nullptr};
};

namespace blasius::gpu {
namespace {

constexpr int kRowMajor = 101;
constexpr int kNoTrans = 111;
constexpr int kTrans = 112;
constexpr int kConjTrans = 113;

/** @brief Whether `v` is `CblasRowMajor` or `CblasColMajor`. */
constexpr bool isLayout(int v) noexcept { return v == kRowMajor || v == 102; }
/** @brief Whether `v` is `CblasNoTrans`, `CblasTrans` or `CblasConjTrans`. */
constexpr bool isTrans(int v) noexcept { return v >= kNoTrans && v <= kConjTrans; }
/** @brief Whether `v` is `CblasUpper` or `CblasLower`. */
constexpr bool isUplo(int v) noexcept { return v == 121 || v == 122; }
/** @brief Whether `v` is `CblasNonUnit` or `CblasUnit`. */
constexpr bool isDiag(int v) noexcept { return v == 131 || v == 132; }
/** @brief Whether `v` is `CblasLeft` or `CblasRight`. */
constexpr bool isSide(int v) noexcept { return v == 141 || v == 142; }

/** @brief Whether an argument survives narrow(). */
template <class A>
constexpr bool fits(A arg) noexcept {
    if constexpr (std::is_same_v<A, std::int64_t>) {
        return std::in_range<std::int32_t>(arg);
    } else {
        return true;
    }
}

/** @brief An argument as the 32-bit names take it: a size cut to 32 bits, anything else unchanged. */
template <class A>
constexpr auto narrow(A arg) noexcept {
    if constexpr (std::is_same_v<A, std::int64_t>) {
        return static_cast<std::int32_t>(arg);
    } else {
        return arg;
    }
}

/**
 * @brief Call a routine of the context's provider: under its 64-bit name, else under its 32-bit one
 *        if every size fits.
 */
template <template <class, class> class Signature, class T, class... Args>
blasius_status call(const abi::gpu_context& ctx, const Routine<Signature, T>& routine, Args... args) noexcept {
    if (routine.wide != nullptr) { return answer(routine.wide(ctx.handle, args...)); }
    if (routine.narrow == nullptr) { return BLASIUS_STATUS_UNSUPPORTED; }
    if (!(fits(args) && ...)) { return BLASIUS_STATUS_BAD_VALUE; }
    return answer(routine.narrow(ctx.handle, narrow(args)...));
}

/** @brief The provider's routines for datatype T. */
template <class T>
const Routines<T>& routinesOf(const abi::gpu_context& ctx) noexcept {
    return std::get<Routines<T>>(ctx.provider->routines);
}

/** @brief `gemm` for every datatype. Row-major: C^T = op(B)^T op(A)^T, so the operands change places. */
template <class T>
blasius_status gemm(const abi::gpu_context* ctx, int layout, int transa, int transb, std::int64_t m, std::int64_t n, std::int64_t k,
                    T alpha, const T* a, std::int64_t lda, const T* b, std::int64_t ldb, T beta, T* c, std::int64_t ldc) noexcept {
    t_vendor_code = 0;
    if (ctx == nullptr || !isLayout(layout) || !isTrans(transa) || !isTrans(transb)) { return BLASIUS_STATUS_BAD_VALUE; }
    if (layout == kRowMajor) {
        std::swap(transa, transb);
        std::swap(m, n);
        std::swap(a, b);
        std::swap(lda, ldb);
    }
    const cublas::Scalar<T> alpha_arg{alpha};
    const cublas::Scalar<T> beta_arg{beta};
    return call(*ctx, routinesOf<T>(*ctx).gemm, cublas::operation(transa), cublas::operation(transb), m, n, k, &alpha_arg.value, a, lda, b,
                ldb, &beta_arg.value, c, ldc);
}

/** @brief `trsm` for every datatype. Row-major: the transposed system, so the side and the triangle flip. */
template <class T>
blasius_status trsm(const abi::gpu_context* ctx, int layout, int side, int uplo, int transa, int diag, std::int64_t m, std::int64_t n,
                    T alpha, const T* a, std::int64_t lda, T* b, std::int64_t ldb) noexcept {
    t_vendor_code = 0;
    if (ctx == nullptr || !isLayout(layout) || !isSide(side) || !isUplo(uplo) || !isTrans(transa) || !isDiag(diag)) {
        return BLASIUS_STATUS_BAD_VALUE;
    }
    if (layout == kRowMajor) {
        side = 141 + 142 - side;
        uplo = 121 + 122 - uplo;
        std::swap(m, n);
    }
    const cublas::Scalar<T> alpha_arg{alpha};
    return call(*ctx, routinesOf<T>(*ctx).trsm, cublas::sideMode(side), cublas::fillMode(uplo), cublas::operation(transa),
                cublas::diagType(diag), m, n, &alpha_arg.value, a, lda, b, ldb);
}

/**
 * @brief `gemv` for every datatype. Row-major: A is the transpose of what the provider sees, so the
 *        operation flips; the conjugate transpose of a complex A becomes its conjugate, which no flag names.
 */
template <class T>
blasius_status gemv(const abi::gpu_context* ctx, int layout, int transa, std::int64_t m, std::int64_t n, T alpha, const T* a,
                    std::int64_t lda, const T* x, std::int64_t incx, T beta, T* y, std::int64_t incy) noexcept {
    t_vendor_code = 0;
    if (ctx == nullptr || !isLayout(layout) || !isTrans(transa)) { return BLASIUS_STATUS_BAD_VALUE; }
    if (layout == kRowMajor) {
        if (transa == kConjTrans && !std::is_floating_point_v<T>) { return BLASIUS_STATUS_UNSUPPORTED; }
        transa = transa == kNoTrans ? kTrans : kNoTrans;
        std::swap(m, n);
    }
    const cublas::Scalar<T> alpha_arg{alpha};
    const cublas::Scalar<T> beta_arg{beta};
    return call(*ctx, routinesOf<T>(*ctx).gemv, cublas::operation(transa), m, n, &alpha_arg.value, a, lda, x, incx, &beta_arg.value, y,
                incy);
}

} // namespace
} // namespace blasius::gpu

using blasius::abi::complex_double;
using blasius::abi::complex_float;
namespace gpu = blasius::gpu;

extern "C" {

blasius_status blasius_gpu_set_provider(const char* library) {
    gpu::t_vendor_code = 0;
    // dlopen("") is the program itself.
    if (library == nullptr || *library == '\0') { return BLASIUS_STATUS_BAD_VALUE; }
    try {
        return gpu::swap(library);
    } catch (...) { return BLASIUS_STATUS_INTERNAL_ERROR; } // out of memory; no exception crosses the C ABI
}

blasius_status blasius_gpu_context_create(blasius_gpu_context** ctx, void* stream) {
    gpu::t_vendor_code = 0;
    if (ctx == nullptr) { return BLASIUS_STATUS_BAD_VALUE; }
    *ctx = nullptr;
    const gpu::Provider* provider = gpu::g_current.load(std::memory_order_acquire);
    if (provider == nullptr) { return BLASIUS_STATUS_NO_PROVIDER; }
    std::unique_ptr<blasius_gpu_context> created{new (std::nothrow) blasius_gpu_context{.provider = provider}};
    if (created == nullptr) { return BLASIUS_STATUS_INTERNAL_ERROR; }
    if (const blasius_status status = gpu::answer(provider->create(&created->handle)); status != BLASIUS_STATUS_OK) { return status; }
    if (const blasius_status status = gpu::answer(provider->set_stream(created->handle, stream)); status != BLASIUS_STATUS_OK) {
        (void)provider->destroy(created->handle);
        return status;
    }
    *ctx = created.release();
    return BLASIUS_STATUS_OK;
}

blasius_status blasius_gpu_context_destroy(blasius_gpu_context* ctx) {
    gpu::t_vendor_code = 0;
    if (ctx == nullptr) { return BLASIUS_STATUS_OK; }
    const std::unique_ptr<blasius_gpu_context> owned{ctx};
    return gpu::answer(owned->provider->destroy(owned->handle));
}

int blasius_gpu_last_vendor_code() { return gpu::t_vendor_code; }

blasius_status blasius_gpu_sgemm(blasius_gpu_context* ctx, int layout, int transa, int transb, int64_t m, int64_t n, int64_t k, float alpha,
                                 const float* a, int64_t lda, const float* b, int64_t ldb, float beta, float* c, int64_t ldc) {
    return gpu::gemm(ctx, layout, transa, transb, m, n, k, alpha, a, lda, b, ldb, beta, c, ldc);
}
blasius_status blasius_gpu_dgemm(blasius_gpu_context* ctx, int layout, int transa, int transb, int64_t m, int64_t n, int64_t k,
                                 double alpha, const double* a, int64_t lda, const double* b, int64_t ldb, double beta, double* c,
                                 int64_t ldc) {
    return gpu::gemm(ctx, layout, transa, transb, m, n, k, alpha, a, lda, b, ldb, beta, c, ldc);
}
blasius_status blasius_gpu_cgemm(blasius_gpu_context* ctx, int layout, int transa, int transb, int64_t m, int64_t n, int64_t k,
                                 complex_float alpha, const void* a, int64_t lda, const void* b, int64_t ldb, complex_float beta, void* c,
                                 int64_t ldc) {
    return gpu::gemm(ctx, layout, transa, transb, m, n, k, alpha, static_cast<const complex_float*>(a), lda,
                     static_cast<const complex_float*>(b), ldb, beta, static_cast<complex_float*>(c), ldc);
}
blasius_status blasius_gpu_zgemm(blasius_gpu_context* ctx, int layout, int transa, int transb, int64_t m, int64_t n, int64_t k,
                                 complex_double alpha, const void* a, int64_t lda, const void* b, int64_t ldb, complex_double beta, void* c,
                                 int64_t ldc) {
    return gpu::gemm(ctx, layout, transa, transb, m, n, k, alpha, static_cast<const complex_double*>(a), lda,
                     static_cast<const complex_double*>(b), ldb, beta, static_cast<complex_double*>(c), ldc);
}

blasius_status blasius_gpu_strsm(blasius_gpu_context* ctx, int layout, int side, int uplo, int transa, int diag, int64_t m, int64_t n,
                                 float alpha, const float* a, int64_t lda, float* b, int64_t ldb) {
    return gpu::trsm(ctx, layout, side, uplo, transa, diag, m, n, alpha, a, lda, b, ldb);
}
blasius_status blasius_gpu_dtrsm(blasius_gpu_context* ctx, int layout, int side, int uplo, int transa, int diag, int64_t m, int64_t n,
                                 double alpha, const double* a, int64_t lda, double* b, int64_t ldb) {
    return gpu::trsm(ctx, layout, side, uplo, transa, diag, m, n, alpha, a, lda, b, ldb);
}
blasius_status blasius_gpu_ctrsm(blasius_gpu_context* ctx, int layout, int side, int uplo, int transa, int diag, int64_t m, int64_t n,
                                 complex_float alpha, const void* a, int64_t lda, void* b, int64_t ldb) {
    return gpu::trsm(ctx, layout, side, uplo, transa, diag, m, n, alpha, static_cast<const complex_float*>(a), lda,
                     static_cast<complex_float*>(b), ldb);
}
blasius_status blasius_gpu_ztrsm(blasius_gpu_context* ctx, int layout, int side, int uplo, int transa, int diag, int64_t m, int64_t n,
                                 complex_double alpha, const void* a, int64_t lda, void* b, int64_t ldb) {
    return gpu::trsm(ctx, layout, side, uplo, transa, diag, m, n, alpha, static_cast<const complex_double*>(a), lda,
                     static_cast<complex_double*>(b), ldb);
}

blasius_status blasius_gpu_sgemv(blasius_gpu_context* ctx, int layout, int transa, int64_t m, int64_t n, float alpha, const float* a,
                                 int64_t lda, const float* x, int64_t incx, float beta, float* y, int64_t incy) {
    return gpu::gemv(ctx, layout, transa, m, n, alpha, a, lda, x, incx, beta, y, incy);
}
blasius_status blasius_gpu_dgemv(blasius_gpu_context* ctx, int layout, int transa, int64_t m, int64_t n, double alpha, const double* a,
                                 int64_t lda, const double* x, int64_t incx, double beta, double* y, int64_t incy) {
    return gpu::gemv(ctx, layout, transa, m, n, alpha, a, lda, x, incx, beta, y, incy);
}
blasius_status blasius_gpu_cgemv(blasius_gpu_context* ctx, int layout, int transa, int64_t m, int64_t n, complex_float alpha, const void* a,
                                 int64_t lda, const void* x, int64_t incx, complex_float beta, void* y, int64_t incy) {
    return gpu::gemv(ctx, layout, transa, m, n, alpha, static_cast<const complex_float*>(a), lda, static_cast<const complex_float*>(x),
                     incx, beta, static_cast<complex_float*>(y), incy);
}
blasius_status blasius_gpu_zgemv(blasius_gpu_context* ctx, int layout, int transa, int64_t m, int64_t n, complex_double alpha,
                                 const void* a, int64_t lda, const void* x, int64_t incx, complex_double beta, void* y, int64_t incy) {
    return gpu::gemv(ctx, layout, transa, m, n, alpha, static_cast<const complex_double*>(a), lda, static_cast<const complex_double*>(x),
                     incx, beta, static_cast<complex_double*>(y), incy);
}

} // extern "C"
