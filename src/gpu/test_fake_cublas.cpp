// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_fake_cublas.cpp
 * @brief A stand-in for cuBLAS in host memory: the entry points libblasius_gpu looks up, with real
 *        arithmetic, on streams that run late.
 *
 * It lets test_gpu.cpp check everything but the vendor's own library without a GPU. As on a device,
 * a call only queues its work: the result appears when the stream is synchronised, or when a handle
 * is destroyed, which waits for the device in cuBLAS too. So a test sees a result that is read too
 * early and work that a Swap disturbs.
 *
 * It is written from the documented behaviour of cuBLAS: column-major only, its own enum values,
 * scalars read during the call through a pointer that is aligned for the type, and status 7 for an
 * invalid argument. Built three times (CMakeLists.txt): as a cuBLAS with both spellings of every
 * routine, as one from before the 64-bit names (FAKE_CUBLAS_OLD), and as one without `trsm`
 * (FAKE_CUBLAS_GAP).
 */
#include <algorithm>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>
#include <vector>

#include "blasius/blasius_types.h"

namespace {

/** @brief The work queued on a stream, in order. */
struct Stream {
    std::vector<std::function<void()>> work;

    /** @brief Run everything queued so far. */
    void run() {
        for (const auto& w : work) {
            w();
        }
        work.clear();
    }
};

/** @brief What a `cublasHandle_t` points to here. */
struct Handle {
    Stream* stream;
};

/** @brief The stream behind a null stream argument. */
Stream& defaultStream() {
    static Stream s;
    return s;
}

/** @brief cuBLAS's CUBLAS_STATUS_NOT_INITIALIZED. */
constexpr int kNotInitialized = 1;
/** @brief cuBLAS's CUBLAS_STATUS_INVALID_VALUE. */
constexpr int kInvalidValue = 7;

/** @brief `x`, conjugated when `conj` says so. */
template <class T>
T maybeConj(T x, bool conj) {
    if constexpr (std::is_floating_point_v<T>) {
        return x;
    } else {
        return conj ? std::conj(x) : x;
    }
}

/** @brief Entry (i, j) of op(A) for a column-major A; `op` is cuBLAS's: 0 A, 1 transpose, 2 conjugate transpose. */
template <class T>
T at(const T* a, std::int64_t lda, int op, std::int64_t i, std::int64_t j) {
    return op == 0 ? a[i + (j * lda)] : maybeConj(a[j + (i * lda)], op == 2);
}

/** @brief An exported function's array as one that std::complex arithmetic works on; real ones as they are. */
template <class T>
T* numbers(T* p) {
    return p;
}
const std::complex<float>* numbers(const blasius_complex_float* p) { return reinterpret_cast<const std::complex<float>*>(p); }
std::complex<float>* numbers(blasius_complex_float* p) { return reinterpret_cast<std::complex<float>*>(p); }
const std::complex<double>* numbers(const blasius_complex_double* p) { return reinterpret_cast<const std::complex<double>*>(p); }
std::complex<double>* numbers(blasius_complex_double* p) { return reinterpret_cast<std::complex<double>*>(p); }

/** @brief Whether every one of `v` is 0 or 1, as cuBLAS's side, fill and diagonal values are. */
template <class... V>
bool binary(V... v) {
    return ((v == 0 || v == 1) && ...);
}

/** @brief Whether a cuBLAS operation value is valid. */
bool validOp(int op) { return op >= 0 && op <= 2; }

/** @brief Whether a scalar's address is one cuBLAS may load with an aligned instruction. */
template <class T>
bool aligned(const T* p) {
    return reinterpret_cast<std::uintptr_t>(p) % sizeof(T) == 0;
}

} // namespace

// NOLINTBEGIN(misc-use-internal-linkage): a fixture shared library: these are its exported ABI
extern "C" {

int fake_create_status = 0; // what the next calls of each kind return
int fake_stream_status = 0;
int fake_routine_status = 0;
int fake_destroy_status = 0;
int fake_live_handles = 0;  // created and not destroyed
int fake_routine_calls = 0; // routines that reached the library
int fake_index_bits = 0;    // of the last one
int fake_unaligned = 0;     // scalars at an address the vendor's type does not allow

void* fake_stream_create() { return new Stream{}; }
void fake_stream_destroy(void* s) { delete static_cast<Stream*>(s); }
void fake_stream_sync(void* s) { (s != nullptr ? *static_cast<Stream*>(s) : defaultStream()).run(); }

int cublasCreate_v2(void** h) {
    if (fake_create_status != 0) { return fake_create_status; }
    *h = new Handle{&defaultStream()};
    ++fake_live_handles;
    return 0;
}

int cublasDestroy_v2(void* h) {
    if (h == nullptr) { return kNotInitialized; }
    auto* handle = static_cast<Handle*>(h);
    handle->stream->run();
    delete handle;
    --fake_live_handles;
    return fake_destroy_status;
}

int cublasSetStream_v2(void* h, void* s) {
    if (fake_stream_status != 0) { return fake_stream_status; }
    static_cast<Handle*>(h)->stream = s != nullptr ? static_cast<Stream*>(s) : &defaultStream();
    return 0;
}

} // extern "C"
// NOLINTEND(misc-use-internal-linkage)

namespace {

/** @brief Count a call; its status when it must not run, else 0. */
template <class I, class T>
int enter(const Handle* h, const T* alpha, const T* beta, bool valid) {
    ++fake_routine_calls;
    fake_index_bits = 8 * sizeof(I);
    if (!aligned(alpha) || !aligned(beta)) { ++fake_unaligned; }
    if (h == nullptr) { return kNotInitialized; }
    if (fake_routine_status != 0) { return fake_routine_status; }
    return valid ? 0 : kInvalidValue;
}

template <class T, class I>
int gemm(Handle* h, int ta, int tb, I m, I n, I k, const T* alpha, const T* a, I lda, const T* b, I ldb, const T* beta, T* c, I ldc) {
    const bool ok = validOp(ta) && validOp(tb) && m >= 0 && n >= 0 && k >= 0 && lda >= std::max<I>(1, ta == 0 ? m : k) &&
        ldb >= std::max<I>(1, tb == 0 ? k : n) && ldc >= std::max<I>(1, m);
    if (const int s = enter<I>(h, alpha, beta, ok); s != 0) { return s; }
    h->stream->work.emplace_back([=, al = *alpha, be = *beta] {
        for (std::int64_t j = 0; j < n; ++j) {
            for (std::int64_t i = 0; i < m; ++i) {
                T sum{};
                for (std::int64_t l = 0; l < k; ++l) {
                    sum += at(a, lda, ta, i, l) * at(b, ldb, tb, l, j);
                }
                T& out = c[i + (j * ldc)];
                out = (al * sum) + (be == T{} ? T{} : be * out);
            }
        }
    });
    return 0;
}

template <class T, class I>
int trsm(Handle* h, int side, int fill, int op, int unit, I m, I n, const T* alpha, const T* a, I lda, T* b, I ldb) {
    const bool ok =
        binary(side, fill, unit) && validOp(op) && m >= 0 && n >= 0 && lda >= std::max<I>(1, side == 0 ? m : n) && ldb >= std::max<I>(1, m);
    if (const int s = enter<I>(h, alpha, alpha, ok); s != 0) { return s; }
    h->stream->work.emplace_back([=, al = *alpha] {
        // One system per column of B (left) or per row (right): M z = r, with M = op(A) or its transpose.
        const std::int64_t order = side == 0 ? m : n;
        const auto entry = [&](std::int64_t i, std::int64_t j) { return side == 0 ? at(a, lda, op, i, j) : at(a, lda, op, j, i); };
        // Upper before: `fill` 1. The operation flips the triangle, and so does the right side.
        const bool upper = ((fill == 1) != (op != 0)) != (side == 1);
        for (std::int64_t s = 0; s < (side == 0 ? n : m); ++s) {
            const auto z = [&](std::int64_t i) -> T& { return side == 0 ? b[i + (s * ldb)] : b[s + (i * ldb)]; };
            for (std::int64_t step = 0; step < order; ++step) {
                const std::int64_t i = upper ? order - 1 - step : step;
                T r = al * z(i);
                for (std::int64_t done = 0; done < step; ++done) {
                    const std::int64_t j = upper ? order - 1 - done : done;
                    r -= entry(i, j) * z(j);
                }
                z(i) = unit == 1 ? r : r / entry(i, i);
            }
        }
    });
    return 0;
}

template <class T, class I>
int gemv(Handle* h, int op, I m, I n, const T* alpha, const T* a, I lda, const T* x, I incx, const T* beta, T* y, I incy) {
    const bool ok = validOp(op) && m >= 0 && n >= 0 && lda >= std::max<I>(1, m) && incx != 0 && incy != 0;
    if (const int s = enter<I>(h, alpha, beta, ok); s != 0) { return s; }
    h->stream->work.emplace_back([=, al = *alpha, be = *beta] {
        const std::int64_t rows = op == 0 ? m : n;
        const std::int64_t cols = op == 0 ? n : m;
        // A negative step walks backwards from the far end, as in BLAS.
        const auto first = [](std::int64_t len, std::int64_t inc) { return inc < 0 ? (1 - len) * inc : 0; };
        for (std::int64_t i = 0; i < rows; ++i) {
            T sum{};
            for (std::int64_t j = 0; j < cols; ++j) {
                sum += at(a, lda, op, i, j) * x[first(cols, incx) + (j * incx)];
            }
            T& out = y[first(rows, incy) + (i * incy)];
            out = (al * sum) + (be == T{} ? T{} : be * out);
        }
    });
    return 0;
}

} // namespace

// The exported names, one set per datatype and spelling. Only the preprocessor can put a name together.
// The types are those libblasius_gpu calls with, which UBSan's function check compares.
// NOLINTBEGIN(bugprone-macro-parentheses): the arguments are types and names
#define FAKE_GEMM(name, T, I)                                                                                                         \
    int name(void* h, int ta, int tb, I m, I n, I k, const T* al, const T* a, I lda, const T* b, I ldb, const T* be, T* c, I ldc) {   \
        return gemm(static_cast<Handle*>(h), ta, tb, m, n, k, numbers(al), numbers(a), lda, numbers(b), ldb, numbers(be), numbers(c), \
                    ldc);                                                                                                             \
    }
#define FAKE_TRSM(name, T, I)                                                                                            \
    int name(void* h, int side, int fill, int op, int unit, I m, I n, const T* al, const T* a, I lda, T* b, I ldb) {     \
        return trsm(static_cast<Handle*>(h), side, fill, op, unit, m, n, numbers(al), numbers(a), lda, numbers(b), ldb); \
    }
#define FAKE_GEMV(name, T, I)                                                                                                          \
    int name(void* h, int op, I m, I n, const T* al, const T* a, I lda, const T* x, I incx, const T* be, T* y, I incy) {               \
        return gemv(static_cast<Handle*>(h), op, m, n, numbers(al), numbers(a), lda, numbers(x), incx, numbers(be), numbers(y), incy); \
    }
#define FAKE_TYPES(ROUTINE, name, suffix, I)                 \
    ROUTINE(cublasS##name##suffix, float, I)                 \
    ROUTINE(cublasD##name##suffix, double, I)                \
    ROUTINE(cublasC##name##suffix, blasius_complex_float, I) \
    ROUTINE(cublasZ##name##suffix, blasius_complex_double, I)
// NOLINTEND(bugprone-macro-parentheses)

// NOLINTBEGIN(misc-use-internal-linkage): a fixture shared library: these are its exported ABI
extern "C" {
FAKE_TYPES(FAKE_GEMM, gemm, _v2, int)
FAKE_TYPES(FAKE_GEMV, gemv, _v2, int)
#ifndef FAKE_CUBLAS_GAP
FAKE_TYPES(FAKE_TRSM, trsm, _v2, int)
#endif
#ifndef FAKE_CUBLAS_OLD
FAKE_TYPES(FAKE_GEMM, gemm, _v2_64, std::int64_t)
FAKE_TYPES(FAKE_GEMV, gemv, _v2_64, std::int64_t)
#ifndef FAKE_CUBLAS_GAP
FAKE_TYPES(FAKE_TRSM, trsm, _v2_64, std::int64_t)
#endif
#endif
} // extern "C"
// NOLINTEND(misc-use-internal-linkage)
