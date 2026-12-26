// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_gpu.cpp
 * @brief libblasius_gpu through its C API: contexts, the routines in both layouts, errors, Gaps,
 *        index range and Swap.
 *
 * Most cases run on a stand-in for cuBLAS in host memory (test_fake_cublas.cpp), whose streams run
 * late, so they need no GPU. The `[cuda]` cases run the same checks on real cuBLAS libraries.
 * BLASIUS_TEST_CUBLAS names them, separated by `:`; without it those cases are skipped, and
 * BLASIUS_EXPECT_PROVIDER=cublas makes that a failure. The driver is opened at run time too, so
 * nothing here needs a CUDA header or library to build.
 */
#include <algorithm>
#include <array>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>

#include "blasius/blasius_gpu.h"

extern "C" blasius_status gpu_c_zgemm(double alpha_real, double alpha_imag, const void* a, const void* b, void* c);

namespace {

constexpr int kRow = 101;
constexpr int kCol = 102;
constexpr int kNoTrans = 111;
constexpr int kTrans = 112;
constexpr int kConjTrans = 113;
constexpr int kUpper = 121;
constexpr int kLower = 122;
constexpr int kNonUnit = 131;
constexpr int kUnit = 132;
constexpr int kLeft = 141;
constexpr int kRight = 142;
constexpr std::int64_t kIntMax = std::numeric_limits<std::int32_t>::max();

template <class T>
constexpr bool kComplex = !std::is_floating_point_v<T>;

// ------------------------------------------------------------ the C API by datatype

/** @brief The one of the four typed functions that is for T. */
template <class T>
constexpr auto pick(auto s, auto d, auto c, auto z) {
    if constexpr (std::is_same_v<T, float>) {
        return s;
    } else if constexpr (std::is_same_v<T, double>) {
        return d;
    } else if constexpr (std::is_same_v<T, std::complex<float>>) {
        return c;
    } else {
        return z;
    }
}

float scalar(float x) { return x; }
double scalar(double x) { return x; }
blasius_complex_float scalar(std::complex<float> x) { return {.real = x.real(), .imag = x.imag()}; }
blasius_complex_double scalar(std::complex<double> x) { return {.real = x.real(), .imag = x.imag()}; }

template <class T>
constexpr auto kGemm = pick<T>(&blasius_gpu_sgemm, &blasius_gpu_dgemm, &blasius_gpu_cgemm, &blasius_gpu_zgemm);
template <class T>
constexpr auto kTrsm = pick<T>(&blasius_gpu_strsm, &blasius_gpu_dtrsm, &blasius_gpu_ctrsm, &blasius_gpu_ztrsm);
template <class T>
constexpr auto kGemv = pick<T>(&blasius_gpu_sgemv, &blasius_gpu_dgemv, &blasius_gpu_cgemv, &blasius_gpu_zgemv);

/** @brief A context, destroyed with the scope. */
using Context = std::unique_ptr<blasius_gpu_context, decltype([](blasius_gpu_context* c) { (void)blasius_gpu_context_destroy(c); })>;

/** @brief A new context on `stream`, which must succeed. */
Context makeContext(void* stream) {
    blasius_gpu_context* ctx = nullptr;
    REQUIRE(blasius_gpu_context_create(&ctx, stream) == BLASIUS_STATUS_OK);
    REQUIRE(ctx != nullptr);
    return Context{ctx};
}

// ------------------------------------------------------------ devices

/** @brief Memory and one stream to run on. */
class Device {
  public:
    Device() = default;
    Device(const Device&) = delete;
    Device(Device&&) = delete;
    Device& operator=(const Device&) = delete;
    Device& operator=(Device&&) = delete;
    virtual ~Device() = default;

    virtual void* alloc(std::size_t bytes) = 0;
    virtual void free(void* p) = 0;
    virtual void put(void* device, const void* host, std::size_t bytes) = 0;
    virtual void get(void* host, const void* device, std::size_t bytes) = 0;
    /** @brief Wait until everything on the stream has run. */
    virtual void sync() = 0;
    /** @brief The stream the program owns. */
    [[nodiscard]] virtual void* stream() const = 0;
};

/** @brief `name` in the library behind `handle`, as a pointer of type P. */
template <class P>
P symbol(void* handle, const char* name) {
    void* p = dlsym(handle, name);
    INFO(name);
    REQUIRE(p != nullptr);
    return reinterpret_cast<P>(p);
}

/** @brief A stand-in cuBLAS and one of its streams; device memory is host memory. */
class Fake final : public Device {
  public:
    explicit Fake(const char* path) : lib_{dlopen(path, RTLD_NOW | RTLD_LOCAL)} {
        REQUIRE(lib_ != nullptr);
        stream_ = symbol<void* (*)()>(lib_, "fake_stream_create")();
        counter("fake_routine_calls") = 0; // an earlier case of the same process may have used the library
    }
    Fake(const Fake&) = delete;
    Fake(Fake&&) = delete;
    Fake& operator=(const Fake&) = delete;
    Fake& operator=(Fake&&) = delete;
    ~Fake() override { symbol<void (*)(void*)>(lib_, "fake_stream_destroy")(stream_); }

    void* alloc(std::size_t bytes) override { return ::operator new(bytes); }
    void free(void* p) override { ::operator delete(p); }
    void put(void* device, const void* host, std::size_t bytes) override { std::memcpy(device, host, bytes); }
    void get(void* host, const void* device, std::size_t bytes) override { std::memcpy(host, device, bytes); }
    void sync() override { syncStream(stream_); }
    [[nodiscard]] void* stream() const override { return stream_; }

    /** @brief Run what is queued on `s`; null is the default stream. */
    void syncStream(void* s) { symbol<void (*)(void*)>(lib_, "fake_stream_sync")(s); }
    /** @brief One of the stand-in's exported counters and switches. */
    int& counter(const char* name) { return *symbol<int*>(lib_, name); }

  private:
    void* lib_;
    void* stream_{nullptr};
};

/** @brief GPU 0 through the CUDA driver, opened at run time, with a stream of our own. */
class Cuda final : public Device {
  public:
    Cuda() : lib_{dlopen("libcuda.so.1", RTLD_NOW | RTLD_LOCAL)} {
        REQUIRE(lib_ != nullptr);
        int device = 0;
        void* context = nullptr;
        REQUIRE(symbol<int (*)(unsigned)>(lib_, "cuInit")(0) == 0);
        REQUIRE(symbol<int (*)(int*, int)>(lib_, "cuDeviceGet")(&device, 0) == 0);
        REQUIRE(symbol<int (*)(void**, int)>(lib_, "cuDevicePrimaryCtxRetain")(&context, device) == 0);
        REQUIRE(symbol<int (*)(void*)>(lib_, "cuCtxPushCurrent_v2")(context) == 0);
        REQUIRE(symbol<int (*)(void**, unsigned)>(lib_, "cuStreamCreate")(&stream_, 0) == 0);
    }
    Cuda(const Cuda&) = delete;
    Cuda(Cuda&&) = delete;
    Cuda& operator=(const Cuda&) = delete;
    Cuda& operator=(Cuda&&) = delete;
    ~Cuda() override { symbol<int (*)(void*)>(lib_, "cuStreamDestroy_v2")(stream_); }

    void* alloc(std::size_t bytes) override {
        void* p = nullptr;
        REQUIRE(symbol<int (*)(void**, std::size_t)>(lib_, "cuMemAlloc_v2")(&p, bytes) == 0);
        return p;
    }
    void free(void* p) override { symbol<int (*)(void*)>(lib_, "cuMemFree_v2")(p); }
    void put(void* device, const void* host, std::size_t bytes) override {
        REQUIRE(symbol<int (*)(void*, const void*, std::size_t)>(lib_, "cuMemcpyHtoD_v2")(device, host, bytes) == 0);
    }
    void get(void* host, const void* device, std::size_t bytes) override {
        REQUIRE(symbol<int (*)(void*, const void*, std::size_t)>(lib_, "cuMemcpyDtoH_v2")(host, device, bytes) == 0);
    }
    void sync() override { REQUIRE(symbol<int (*)(void*)>(lib_, "cuStreamSynchronize")(stream_) == 0); }
    [[nodiscard]] void* stream() const override { return stream_; }

    /** @brief Whether work is still running on the stream (CUDA_ERROR_NOT_READY). */
    [[nodiscard]] bool busy() const { return symbol<int (*)(void*)>(lib_, "cuStreamQuery")(stream_) == 600; }
    /** @brief Wait for the whole CUDA context, the default stream included. */
    void syncAll() { REQUIRE(symbol<int (*)()>(lib_, "cuCtxSynchronize")() == 0); }

  private:
    void* lib_;
    void* stream_{nullptr};
};

/** @brief A copy of a host vector in device memory. */
template <class T>
class Buffer {
  public:
    Buffer(Device& device, const std::vector<T>& host) :
        device_{device}, size_{host.size()}, data_{static_cast<T*>(device.alloc(host.size() * sizeof(T)))} {
        device_.put(data_, host.data(), size_ * sizeof(T));
    }
    Buffer(const Buffer&) = delete;
    Buffer(Buffer&&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    Buffer& operator=(Buffer&&) = delete;
    ~Buffer() { device_.free(data_); }

    [[nodiscard]] T* data() const { return data_; }
    /** @brief The contents now, whatever the stream has done. */
    [[nodiscard]] std::vector<T> read() const {
        std::vector<T> host(size_);
        device_.get(host.data(), data_, size_ * sizeof(T));
        return host;
    }

  private:
    Device& device_;
    std::size_t size_;
    T* data_;
};

// ------------------------------------------------------------ matrices and a plain oracle

template <class T>
T conjugate(T x) {
    if constexpr (kComplex<T>) {
        return std::conj(x);
    } else {
        return x;
    }
}

/** @brief A small value that differs from entry to entry. */
template <class T>
T value(std::int64_t seed) {
    const auto part = [&](std::int64_t s) { return static_cast<float>((s * 37 % 19) - 9) / 4.0F; };
    if constexpr (kComplex<T>) {
        return T{part(seed), part(seed + 5)};
    } else {
        return T{part(seed)};
    }
}

/** @brief A matrix in host memory with two spare entries at the end of every row or column. */
template <class T>
struct Matrix {
    int layout;
    std::int64_t rows;
    std::int64_t cols;
    std::int64_t ld;
    std::vector<T> v;

    Matrix(int order, std::int64_t m, std::int64_t n, std::int64_t seed) :
        layout{order}, rows{m}, cols{n}, ld{(order == kRow ? n : m) + 2}, v(static_cast<std::size_t>(ld * (order == kRow ? m : n))) {
        for (std::size_t i = 0; i < v.size(); ++i) {
            v[i] = value<T>(seed + static_cast<std::int64_t>(i));
        }
    }
    T& at(std::int64_t i, std::int64_t j) { return v[static_cast<std::size_t>(layout == kRow ? (i * ld) + j : i + (j * ld))]; }
    /** @brief Entry (i, j) of op(this). */
    T op(int trans, std::int64_t i, std::int64_t j) {
        if (trans == kNoTrans) { return at(i, j); }
        return trans == kConjTrans ? conjugate(at(j, i)) : at(j, i);
    }
};

/** @brief Whether two arrays agree entry by entry up to rounding, the spare entries included. */
template <class T>
bool close(const std::vector<T>& got, const std::vector<T>& want) {
    using Real = decltype(std::abs(T{}));
    return got.size() == want.size() && std::equal(got.begin(), got.end(), want.begin(), [](T g, T w) {
               return std::abs(g - w) <= Real{200} * std::numeric_limits<Real>::epsilon() * (Real{1} + std::abs(w));
           });
}

template <class T>
void checkGemm(Device& dev, blasius_gpu_context* ctx, int layout, int ta, int tb) {
    CAPTURE(layout, ta, tb);
    constexpr std::int64_t m = 5;
    constexpr std::int64_t n = 4;
    constexpr std::int64_t k = 3;
    const T alpha = value<T>(3);
    const T beta = value<T>(4);
    Matrix<T> a = ta == kNoTrans ? Matrix<T>{layout, m, k, 1} : Matrix<T>{layout, k, m, 1};
    Matrix<T> b = tb == kNoTrans ? Matrix<T>{layout, k, n, 2} : Matrix<T>{layout, n, k, 2};
    Matrix<T> c{layout, m, n, 6};
    const Buffer<T> da{dev, a.v};
    const Buffer<T> db{dev, b.v};
    const Buffer<T> dc{dev, c.v};
    REQUIRE(kGemm<T>(ctx, layout, ta, tb, m, n, k, scalar(alpha), da.data(), a.ld, db.data(), b.ld, scalar(beta), dc.data(), c.ld) ==
            BLASIUS_STATUS_OK);
    for (std::int64_t i = 0; i < m; ++i) {
        for (std::int64_t j = 0; j < n; ++j) {
            T sum{};
            for (std::int64_t l = 0; l < k; ++l) {
                sum += a.op(ta, i, l) * b.op(tb, l, j);
            }
            c.at(i, j) = (alpha * sum) + (beta * c.at(i, j));
        }
    }
    dev.sync();
    CHECK(close(dc.read(), c.v));
}

template <class T>
void checkTrsm(Device& dev, blasius_gpu_context* ctx, int layout, int side, int uplo, int ta, int diag) {
    CAPTURE(layout, side, uplo, ta, diag);
    constexpr std::int64_t m = 5;
    constexpr std::int64_t n = 3;
    const std::int64_t order = side == kLeft ? m : n;
    const T alpha = value<T>(3);
    // `stored` is what the routine gets, with a wrong value wherever it must not look; `a` is what that means.
    Matrix<T> stored{layout, order, order, 1};
    Matrix<T> a{layout, order, order, 1};
    for (std::int64_t i = 0; i < order; ++i) {
        for (std::int64_t j = 0; j < order; ++j) {
            const bool inside = uplo == kUpper ? i < j : i > j;
            if (i == j) {
                a.at(i, j) = diag == kUnit ? T{1} : T{8} + value<T>(i);
                stored.at(i, j) = diag == kUnit ? T{1000} : a.at(i, j);
            } else if (!inside) {
                a.at(i, j) = T{};
                stored.at(i, j) = T{1000};
            }
        }
    }
    // Choose X and compute B, so the answer is known: op(A) X = alpha B, or X op(A) = alpha B.
    Matrix<T> x{layout, m, n, 9};
    Matrix<T> b = x;
    for (std::int64_t i = 0; i < m; ++i) {
        for (std::int64_t j = 0; j < n; ++j) {
            T sum{};
            for (std::int64_t l = 0; l < order; ++l) {
                sum += side == kLeft ? a.op(ta, i, l) * x.at(l, j) : x.at(i, l) * a.op(ta, l, j);
            }
            b.at(i, j) = sum / alpha;
        }
    }
    const Buffer<T> da{dev, stored.v};
    const Buffer<T> db{dev, b.v};
    REQUIRE(kTrsm<T>(ctx, layout, side, uplo, ta, diag, m, n, scalar(alpha), da.data(), stored.ld, db.data(), b.ld) == BLASIUS_STATUS_OK);
    dev.sync();
    CHECK(close(db.read(), x.v));
}

template <class T>
void checkGemv(Device& dev, blasius_gpu_context* ctx, int layout, int ta, std::int64_t incx, std::int64_t incy) {
    CAPTURE(layout, ta, incx, incy);
    constexpr std::int64_t m = 5;
    constexpr std::int64_t n = 3;
    const std::int64_t rows = ta == kNoTrans ? m : n;
    const std::int64_t cols = ta == kNoTrans ? n : m;
    const T alpha = value<T>(3);
    const T beta = value<T>(4);
    Matrix<T> a{layout, m, n, 1};
    std::vector<T> x(static_cast<std::size_t>(cols * std::abs(incx)));
    std::vector<T> y(static_cast<std::size_t>(rows * std::abs(incy)));
    for (std::size_t i = 0; i < x.size(); ++i) {
        x[i] = value<T>(11 + static_cast<std::int64_t>(i));
    }
    for (std::size_t i = 0; i < y.size(); ++i) {
        y[i] = value<T>(17 + static_cast<std::int64_t>(i));
    }
    // As in BLAS, a negative step starts at the far end.
    const auto index = [](std::int64_t i, std::int64_t len, std::int64_t inc) {
        return static_cast<std::size_t>(inc > 0 ? i * inc : (i - len + 1) * inc);
    };
    const Buffer<T> da{dev, a.v};
    const Buffer<T> dx{dev, x};
    const Buffer<T> dy{dev, y};
    const blasius_status status =
        kGemv<T>(ctx, layout, ta, m, n, scalar(alpha), da.data(), a.ld, dx.data(), incx, scalar(beta), dy.data(), incy);
    if (kComplex<T> && layout == kRow && ta == kConjTrans) {
        // No flag asks a column-major provider for the conjugate alone, and nothing is copied behind the caller's back.
        CHECK(status == BLASIUS_STATUS_UNSUPPORTED);
        CHECK(blasius_gpu_last_vendor_code() == 0);
    } else {
        REQUIRE(status == BLASIUS_STATUS_OK);
        for (std::int64_t i = 0; i < rows; ++i) {
            T sum{};
            for (std::int64_t j = 0; j < cols; ++j) {
                sum += a.op(ta, i, j) * x[index(j, cols, incx)];
            }
            T& out = y[index(i, rows, incy)];
            out = (alpha * sum) + (beta * out);
        }
    }
    dev.sync();
    CHECK(close(dy.read(), y));
}

/** @brief Every routine, layout and flag for one datatype. */
template <class T>
void checkRoutines(Device& dev, blasius_gpu_context* ctx) {
    for (const int layout : {kRow, kCol}) {
        for (const int ta : {kNoTrans, kTrans, kConjTrans}) {
            for (const int tb : {kNoTrans, kTrans, kConjTrans}) {
                checkGemm<T>(dev, ctx, layout, ta, tb);
            }
            for (const int side : {kLeft, kRight}) {
                for (const int uplo : {kUpper, kLower}) {
                    for (const int diag : {kNonUnit, kUnit}) {
                        checkTrsm<T>(dev, ctx, layout, side, uplo, ta, diag);
                    }
                }
            }
            checkGemv<T>(dev, ctx, layout, ta, 1, 1);
            checkGemv<T>(dev, ctx, layout, ta, -2, 3);
        }
    }
}

/** @brief `c = a * b` for 1x1 matrices of double: the smallest call that computes something. */
blasius_status multiply(blasius_gpu_context* ctx, const double* a, const double* b, double* c) {
    return blasius_gpu_dgemm(ctx, kCol, kNoTrans, kNoTrans, 1, 1, 1, 1.0, a, 1, b, 1, 0.0, c, 1);
}

} // namespace

// First in the file: when one process runs every case, no provider has been chosen yet only here.
TEST_CASE("No GPU library is opened until the program names one", "[gpu]") {
    int marker = 0;
    auto* ctx = reinterpret_cast<blasius_gpu_context*>(&marker);
    CHECK(blasius_gpu_context_create(&ctx, nullptr) == BLASIUS_STATUS_NO_PROVIDER);
    CHECK(ctx == nullptr);
    CHECK(blasius_gpu_last_vendor_code() == 0);
    std::ifstream maps{"/proc/self/maps"};
    for (std::string line; std::getline(maps, line);) {
        CAPTURE(line);
        CHECK(line.find("libcublas") == std::string::npos);
        CHECK(line.find("libcuda") == std::string::npos);
    }
}

TEST_CASE("A library that is not cuBLAS is refused and the earlier choice stays", "[gpu]") {
    Fake fake{FAKE_CUBLAS};
    REQUIRE(blasius_gpu_set_provider(FAKE_CUBLAS) == BLASIUS_STATUS_OK);
    CHECK(blasius_gpu_set_provider(nullptr) == BLASIUS_STATUS_BAD_VALUE);
    CHECK(blasius_gpu_set_provider("") == BLASIUS_STATUS_BAD_VALUE);
    CHECK(blasius_gpu_set_provider("libm.so.6") == BLASIUS_STATUS_SYMBOL_NOT_FOUND);
    REQUIRE(blasius_gpu_set_provider("/no/such/libcublas.so") == BLASIUS_STATUS_LIBRARY_NOT_FOUND);
    const char* reason = dlerror(); // NOLINT(concurrency-mt-unsafe): glibc keeps the dlerror state per thread
    REQUIRE(reason != nullptr);
    CHECK(std::string_view{reason}.find("/no/such/libcublas.so") != std::string_view::npos);

    const Context ctx = makeContext(fake.stream());
    CHECK(fake.counter("fake_live_handles") == 1);
}

TEST_CASE("A context reports why it was not created and leaks nothing", "[gpu]") {
    Fake fake{FAKE_CUBLAS};
    REQUIRE(blasius_gpu_set_provider(FAKE_CUBLAS) == BLASIUS_STATUS_OK);
    CHECK(blasius_gpu_context_create(nullptr, fake.stream()) == BLASIUS_STATUS_BAD_VALUE);
    CHECK(blasius_gpu_context_destroy(nullptr) == BLASIUS_STATUS_OK);

    for (const char* failing : {"fake_create_status", "fake_stream_status"}) {
        CAPTURE(failing);
        fake.counter(failing) = 3; // CUBLAS_STATUS_ALLOC_FAILED
        int marker = 0;
        auto* ctx = reinterpret_cast<blasius_gpu_context*>(&marker);
        CHECK(blasius_gpu_context_create(&ctx, fake.stream()) == BLASIUS_STATUS_PROVIDER_FAILURE);
        CHECK(blasius_gpu_last_vendor_code() == 3);
        CHECK(ctx == nullptr);
        CHECK(fake.counter("fake_live_handles") == 0);
        fake.counter(failing) = 0;
    }

    blasius_gpu_context* ctx = makeContext(fake.stream()).release();
    CHECK(blasius_gpu_last_vendor_code() == 0);
    fake.counter("fake_destroy_status") = 1;
    CHECK(blasius_gpu_context_destroy(ctx) == BLASIUS_STATUS_PROVIDER_FAILURE);
    CHECK(blasius_gpu_last_vendor_code() == 1);
    CHECK(fake.counter("fake_live_handles") == 0);
    fake.counter("fake_destroy_status") = 0;
}

TEMPLATE_TEST_CASE("Every routine is right in both layouts", "[gpu]", float, double, std::complex<float>, std::complex<double>) {
    // The older library has no 64-bit names: the same calls go through the 32-bit ones.
    for (const auto& [path, bits] : {
             std::pair{FAKE_CUBLAS,     64},
             std::pair{FAKE_CUBLAS_OLD, 32},
    }) {
        CAPTURE(path);
        Fake fake{path};
        REQUIRE(blasius_gpu_set_provider(path) == BLASIUS_STATUS_OK);
        const Context ctx = makeContext(fake.stream());
        checkRoutines<TestType>(fake, ctx.get());
        CHECK(fake.counter("fake_index_bits") == bits);
        CHECK(fake.counter("fake_unaligned") == 0);
    }
}

TEST_CASE("A call only queues its work, on the caller's stream", "[gpu]") {
    Fake fake{FAKE_CUBLAS};
    REQUIRE(blasius_gpu_set_provider(FAKE_CUBLAS) == BLASIUS_STATUS_OK);
    const double a = 6;
    const double b = 7;
    double on_stream = -1;
    double on_default = -1;
    const Context ctx = makeContext(fake.stream());
    const Context default_ctx = makeContext(nullptr);
    CHECK(multiply(ctx.get(), &a, &b, &on_stream) == BLASIUS_STATUS_OK);
    CHECK(multiply(default_ctx.get(), &a, &b, &on_default) == BLASIUS_STATUS_OK);
    CHECK(on_stream == -1);
    fake.sync();
    CHECK(on_stream == 42);
    CHECK(on_default == -1);
    fake.syncStream(nullptr);
    CHECK(on_default == 42);
}

TEST_CASE("Bad arguments return a status, with the provider's own number", "[gpu]") {
    Fake fake{FAKE_CUBLAS};
    REQUIRE(blasius_gpu_set_provider(FAKE_CUBLAS) == BLASIUS_STATUS_OK);
    // Before the context, which runs what is still queued when it goes.
    const std::array<double, 4> a{1, 2, 3, 4};
    std::array<double, 4> c{};
    const Context holder = makeContext(fake.stream());
    auto* ctx = holder.get();
    const auto gemm = [&](blasius_gpu_context* on, int layout, int ta, int tb, std::int64_t lda) {
        return blasius_gpu_dgemm(on, layout, ta, tb, 2, 2, 2, 1.0, a.data(), lda, a.data(), 2, 0.0, c.data(), 2);
    };
    const auto trsm = [&](int layout, int side, int uplo, int ta, int diag) {
        return blasius_gpu_dtrsm(ctx, layout, side, uplo, ta, diag, 2, 2, 1.0, a.data(), 2, c.data(), 2);
    };
    const auto gemv = [&](int layout, int ta) {
        return blasius_gpu_dgemv(ctx, layout, ta, 2, 2, 1.0, a.data(), 2, a.data(), 1, 0.0, c.data(), 1);
    };

    const int before = fake.counter("fake_routine_calls");
    // A wrong flag is one BLASius cannot translate: the provider is not asked.
    for (const int bad : {0, 100, 103, 110, 114, 120, 123, 130, 133, 140, 143}) {
        CAPTURE(bad);
        CHECK(gemm(ctx, bad, kNoTrans, kNoTrans, 2) == BLASIUS_STATUS_BAD_VALUE);
        CHECK(gemm(ctx, kCol, bad, kNoTrans, 2) == BLASIUS_STATUS_BAD_VALUE);
        CHECK(gemm(ctx, kRow, kNoTrans, bad, 2) == BLASIUS_STATUS_BAD_VALUE);
        CHECK(trsm(bad, kLeft, kUpper, kNoTrans, kUnit) == BLASIUS_STATUS_BAD_VALUE);
        CHECK(trsm(kRow, bad, kUpper, kNoTrans, kUnit) == BLASIUS_STATUS_BAD_VALUE);
        CHECK(trsm(kCol, kLeft, bad, kNoTrans, kUnit) == BLASIUS_STATUS_BAD_VALUE);
        CHECK(trsm(kCol, kLeft, kUpper, bad, kUnit) == BLASIUS_STATUS_BAD_VALUE);
        CHECK(trsm(kCol, kLeft, kUpper, kNoTrans, bad) == BLASIUS_STATUS_BAD_VALUE);
        CHECK(gemv(bad, kNoTrans) == BLASIUS_STATUS_BAD_VALUE);
        CHECK(gemv(kRow, bad) == BLASIUS_STATUS_BAD_VALUE);
    }
    CHECK(gemm(nullptr, kCol, kNoTrans, kNoTrans, 2) == BLASIUS_STATUS_BAD_VALUE);
    CHECK(fake.counter("fake_routine_calls") == before);
    CHECK(blasius_gpu_last_vendor_code() == 0);

    // What only the provider checks comes back with its number, which the next call replaces.
    CHECK(gemm(ctx, kCol, kNoTrans, kNoTrans, 1) == BLASIUS_STATUS_BAD_VALUE);
    CHECK(blasius_gpu_last_vendor_code() == 7);
    std::thread{[] { CHECK(blasius_gpu_last_vendor_code() == 0); }}.join();
    CHECK(gemm(ctx, kCol, kNoTrans, kNoTrans, 2) == BLASIUS_STATUS_OK);
    CHECK(blasius_gpu_last_vendor_code() == 0);

    // An error that BLASius found has no vendor number, whatever the call before it left.
    const auto after_vendor_error = [&](auto refused) {
        CHECK(gemm(ctx, kCol, kNoTrans, kNoTrans, 1) == BLASIUS_STATUS_BAD_VALUE);
        CHECK(blasius_gpu_last_vendor_code() == 7);
        CHECK(refused() == BLASIUS_STATUS_BAD_VALUE);
        CHECK(blasius_gpu_last_vendor_code() == 0);
    };
    after_vendor_error([&] { return gemm(ctx, 0, kNoTrans, kNoTrans, 2); });
    after_vendor_error([&] { return trsm(0, kLeft, kUpper, kNoTrans, kUnit); });
    after_vendor_error([&] { return gemv(0, kNoTrans); });
    after_vendor_error([] { return blasius_gpu_set_provider(""); });
    after_vendor_error([] { return blasius_gpu_context_create(nullptr, nullptr); });

    for (const auto& [code, status] : {
             std::pair{1,   blasius_status{BLASIUS_STATUS_PROVIDER_FAILURE}},
             std::pair{3,   blasius_status{BLASIUS_STATUS_PROVIDER_FAILURE}},
             std::pair{8,   blasius_status{BLASIUS_STATUS_UNSUPPORTED}     },
             std::pair{13,  blasius_status{BLASIUS_STATUS_PROVIDER_FAILURE}},
             std::pair{15,  blasius_status{BLASIUS_STATUS_UNSUPPORTED}     },
             std::pair{999, blasius_status{BLASIUS_STATUS_PROVIDER_FAILURE}},
    }) {
        CAPTURE(code);
        fake.counter("fake_routine_status") = code;
        CHECK(gemm(ctx, kCol, kNoTrans, kNoTrans, 2) == status);
        CHECK(blasius_gpu_last_vendor_code() == code);
    }
    fake.counter("fake_routine_status") = 0;
}

TEST_CASE("A Gap returns a status and nothing else serves the call", "[gpu]") {
    Fake full{FAKE_CUBLAS};
    Fake gap{FAKE_CUBLAS_GAP};
    REQUIRE(blasius_gpu_set_provider(FAKE_CUBLAS) == BLASIUS_STATUS_OK); // a provider that has the routine is loaded too
    REQUIRE(blasius_gpu_set_provider(FAKE_CUBLAS_GAP) == BLASIUS_STATUS_OK);
    const Context ctx = makeContext(gap.stream());
    const double a = 2;
    double b = 8;
    CHECK(blasius_gpu_dtrsm(ctx.get(), kCol, kLeft, kUpper, kNoTrans, kNonUnit, 1, 1, 1.0, &a, 1, &b, 1) == BLASIUS_STATUS_UNSUPPORTED);
    CHECK(blasius_gpu_last_vendor_code() == 0);
    gap.sync();
    full.syncStream(nullptr);
    CHECK(b == 8);
    CHECK(full.counter("fake_routine_calls") == 0);
    CHECK(gap.counter("fake_routine_calls") == 0);
    // The routines it has still work.
    CHECK(multiply(ctx.get(), &a, &a, &b) == BLASIUS_STATUS_OK);
    gap.sync();
    CHECK(b == 4);
}

TEST_CASE("A size beyond 32 bits is refused where the provider has only 32-bit names", "[gpu]") {
    const double a = 1;
    double c = 5;
    // m = 0: nothing is computed, so only the sizes matter.
    const auto gemm = [&](blasius_gpu_context* ctx, std::int64_t n, std::int64_t ldb) {
        return blasius_gpu_dgemm(ctx, kCol, kNoTrans, kTrans, 0, n, 1, 1.0, &a, 1, &a, ldb, 0.0, &c, 1);
    };
    const auto gemv = [&](blasius_gpu_context* ctx, std::int64_t incx) {
        return blasius_gpu_dgemv(ctx, kCol, kNoTrans, 0, 1, 1.0, &a, 1, &a, incx, 0.0, &c, 1);
    };
    {
        Fake fake{FAKE_CUBLAS};
        REQUIRE(blasius_gpu_set_provider(FAKE_CUBLAS) == BLASIUS_STATUS_OK);
        const Context ctx = makeContext(fake.stream());
        CHECK(gemm(ctx.get(), 0, kIntMax + 1) == BLASIUS_STATUS_OK);
        CHECK(gemv(ctx.get(), -kIntMax - 2) == BLASIUS_STATUS_OK);
        fake.sync();
    }
    Fake fake{FAKE_CUBLAS_OLD};
    REQUIRE(blasius_gpu_set_provider(FAKE_CUBLAS_OLD) == BLASIUS_STATUS_OK);
    const Context ctx = makeContext(fake.stream());
    CHECK(gemm(ctx.get(), 0, kIntMax) == BLASIUS_STATUS_OK);
    CHECK(gemv(ctx.get(), -kIntMax - 1) == BLASIUS_STATUS_OK);
    const int before = fake.counter("fake_routine_calls");
    CHECK(gemm(ctx.get(), 0, kIntMax + 1) == BLASIUS_STATUS_BAD_VALUE);
    CHECK(gemm(ctx.get(), 1, (2 * (kIntMax + 1)) + 1) == BLASIUS_STATUS_BAD_VALUE); // 1 if it were cut to 32 bits
    CHECK(gemv(ctx.get(), -kIntMax - 2) == BLASIUS_STATUS_BAD_VALUE);
    CHECK(blasius_gpu_last_vendor_code() == 0);
    CHECK(fake.counter("fake_routine_calls") == before);
    fake.sync();
    CHECK(c == 5);
}

TEST_CASE("A Swap leaves contexts and pending work alone", "[gpu]") {
    Fake first{FAKE_CUBLAS};
    Fake second{FAKE_CUBLAS_OLD};
    REQUIRE(blasius_gpu_set_provider(FAKE_CUBLAS) == BLASIUS_STATUS_OK);
    const double a = 6;
    const double b = 7;
    double before = -1;
    double after = -1;
    double other = -1;
    const Context old_ctx = makeContext(first.stream());
    REQUIRE(multiply(old_ctx.get(), &a, &b, &before) == BLASIUS_STATUS_OK);

    REQUIRE(blasius_gpu_set_provider(FAKE_CUBLAS_OLD) == BLASIUS_STATUS_OK);
    CHECK(before == -1); // destroying the handle would have waited for the work
    CHECK(first.counter("fake_live_handles") == 1);

    const Context new_ctx = makeContext(second.stream());
    CHECK(second.counter("fake_live_handles") == 1);
    // The older context still calls its own provider, the new one the new provider.
    REQUIRE(multiply(old_ctx.get(), &a, &a, &after) == BLASIUS_STATUS_OK);
    REQUIRE(multiply(new_ctx.get(), &b, &b, &other) == BLASIUS_STATUS_OK);
    CHECK(first.counter("fake_routine_calls") == 2);
    CHECK(second.counter("fake_routine_calls") == 1);
    first.sync();
    CHECK(before == 42);
    CHECK(after == 36);
    CHECK(other == -1);
    second.sync();
    CHECK(other == 49);

    // And back, to a provider that is loaded already.
    REQUIRE(blasius_gpu_set_provider(FAKE_CUBLAS) == BLASIUS_STATUS_OK);
    const Context again = makeContext(first.stream());
    CHECK(first.counter("fake_live_handles") == 2);
    CHECK(second.counter("fake_live_handles") == 1);
}

TEST_CASE("Contexts can be created while another thread Swaps", "[gpu]") {
    REQUIRE(blasius_gpu_set_provider(FAKE_CUBLAS_GAP) == BLASIUS_STATUS_OK);
    std::thread swapping{[] {
        for (int i = 0; i < 200; ++i) {
            CHECK(blasius_gpu_set_provider(i % 2 == 0 ? FAKE_CUBLAS : FAKE_CUBLAS_OLD) == BLASIUS_STATUS_OK);
        }
    }};
    int failed = 0;
    for (int i = 0; i < 200; ++i) {
        blasius_gpu_context* ctx = nullptr;
        failed += blasius_gpu_context_create(&ctx, nullptr) == BLASIUS_STATUS_OK ? 0 : 1;
        failed += blasius_gpu_context_destroy(ctx) == BLASIUS_STATUS_OK ? 0 : 1;
    }
    swapping.join();
    CHECK(failed == 0);
}

TEST_CASE("A C caller passes complex scalars by value", "[gpu]") {
    REQUIRE(blasius_gpu_set_provider(FAKE_CUBLAS) == BLASIUS_STATUS_OK);
    const std::complex<double> a{1, 2};
    const std::complex<double> b{3, -1};
    std::complex<double> c;
    REQUIRE(gpu_c_zgemm(0.5, 4, &a, &b, &c) == BLASIUS_STATUS_OK);
    CHECK(c == std::complex<double>{0.5, 4} * a * b);
}

// ------------------------------------------------------------ real cuBLAS

namespace {

/** @brief The cuBLAS libraries BLASIUS_TEST_CUBLAS names; skips, or fails when they are expected, without it. */
std::vector<std::string> cublasLibraries() {
    const char* list = std::getenv("BLASIUS_TEST_CUBLAS"); // NOLINT(concurrency-mt-unsafe): nothing writes the environment here
    if (list == nullptr || *list == '\0') {
        const char* expected = std::getenv("BLASIUS_EXPECT_PROVIDER"); // NOLINT(concurrency-mt-unsafe): as above
        if (expected != nullptr && std::string_view{expected} == "cublas") {
            FAIL("BLASIUS_EXPECT_PROVIDER=cublas but BLASIUS_TEST_CUBLAS is not set");
        }
        SKIP("needs an NVIDIA GPU: BLASIUS_TEST_CUBLAS names the cuBLAS libraries to test, separated by ':'");
    }
    std::vector<std::string> paths{""};
    for (const char c : std::string_view{list}) {
        if (c == ':') {
            paths.emplace_back();
        } else {
            paths.back() += c;
        }
    }
    return paths;
}

/** @brief A context on each library, made one after another by Swaps, all on one stream; prints their versions. */
std::vector<Context> contextsOnEach(const std::vector<std::string>& paths, void* stream) {
    std::vector<Context> contexts;
    for (const auto& path : paths) {
        CAPTURE(path);
        REQUIRE(blasius_gpu_set_provider(path.c_str()) == BLASIUS_STATUS_OK);
        contexts.push_back(makeContext(stream));
        void* lib = dlopen(path.c_str(), RTLD_NOW | RTLD_NOLOAD);
        REQUIRE(lib != nullptr);
        std::array<int, 3> version{};
        for (int part = 0; part < 3; ++part) {
            symbol<int (*)(int, int*)>(lib, "cublasGetProperty")(part, &version.at(static_cast<std::size_t>(part)));
        }
        dlclose(lib);
        std::cout << "cuBLAS " << version[0] << '.' << version[1] << '.' << version[2] << ": " << path << '\n';
    }
    return contexts;
}

} // namespace

TEST_CASE("cuBLAS: every routine is right on each version, in one process and on one stream", "[gpu][cuda]") {
    const auto paths = cublasLibraries();
    Cuda gpu;
    const auto contexts = contextsOnEach(paths, gpu.stream());
    for (std::size_t i = 0; i < contexts.size(); ++i) {
        CAPTURE(paths[i]);
        checkRoutines<float>(gpu, contexts[i].get());
        checkRoutines<double>(gpu, contexts[i].get());
        checkRoutines<std::complex<float>>(gpu, contexts[i].get());
        checkRoutines<std::complex<double>>(gpu, contexts[i].get());
    }
}

TEST_CASE("cuBLAS: the null stream is the vendor's default stream", "[gpu][cuda]") {
    const auto paths = cublasLibraries();
    Cuda gpu;
    for (const auto& ctx : contextsOnEach(paths, nullptr)) {
        const Buffer<double> a{gpu, {6}};
        const Buffer<double> c{gpu, {-1}};
        REQUIRE(multiply(ctx.get(), a.data(), a.data(), c.data()) == BLASIUS_STATUS_OK);
        gpu.syncAll();
        CHECK(c.read() == std::vector<double>{36});
    }
}

TEST_CASE("cuBLAS: an error has a status and the vendor's number", "[gpu][cuda]") {
    const auto paths = cublasLibraries();
    Cuda gpu;
    for (const auto& ctx : contextsOnEach(paths, gpu.stream())) {
        const Buffer<double> a{
            gpu, {1, 2, 3, 4}
        };
        CHECK(blasius_gpu_dgemm(ctx.get(), kCol, kNoTrans, kNoTrans, 2, 2, 2, 1.0, a.data(), 1, a.data(), 2, 0.0, a.data(), 2) ==
              BLASIUS_STATUS_BAD_VALUE); // lda < m
        CHECK(blasius_gpu_last_vendor_code() == 7);
    }
}

TEST_CASE("cuBLAS: a Swap does not wait for work in flight or disturb it", "[gpu][cuda]") {
    const auto paths = cublasLibraries();
    Cuda gpu;
    const auto contexts = contextsOnEach(paths, gpu.stream());
    constexpr std::int64_t n = 4000; // about half a second of dgemm on a desktop GPU
    const Buffer<double> ones{gpu, std::vector<double>(static_cast<std::size_t>(n * n), 1.0)};
    const Buffer<double> c{gpu, std::vector<double>(static_cast<std::size_t>(n * n), -1.0)};
    REQUIRE(blasius_gpu_dgemm(contexts.front().get(), kCol, kNoTrans, kNoTrans, n, n, n, 1.0, ones.data(), n, ones.data(), n, 0.0, c.data(),
                              n) == BLASIUS_STATUS_OK);
    REQUIRE(blasius_gpu_set_provider(paths.back().c_str()) == BLASIUS_STATUS_OK);
    CHECK(gpu.busy());
    gpu.sync();
    CHECK(c.read() == std::vector<double>(static_cast<std::size_t>(n * n), static_cast<double>(n)));
}
