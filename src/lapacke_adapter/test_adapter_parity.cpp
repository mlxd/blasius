// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_adapter_parity.cpp
 * @brief LAPACKE Adapter parity: the Adapter over a reference Fortran LAPACK must give
 *        bit-identical results to the native LAPACKE built over the same Fortran LAPACK, row- and
 *        column-major, at both widths.
 *
 * Libraries come from BLASIUS_ADAPTER_{REF,NATIVE}_{LP64,ILP64} (CMake cache
 * variables; the system OpenBLAS by default, which carries netlib LAPACKE and
 * Fortran LAPACK in one library). A test skips when its library won't load or has no LAPACKE.
 */
#include <catch2/catch_test_macros.hpp>
#include <complex>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <memory>
#include <string>
#include <vector>

#include "lapacke_adapter.hpp"

namespace lpk = blasius::lapacke_adapter;
namespace cfg = blasius::config;
using lpk::IndexWidth;

namespace {

constexpr int kRowMajor = 101;
constexpr int kColMajor = 102;

/** @brief Whether two arrays hold the same bits (NaNs and signed zeros included). */
template <class T>
bool sameBits(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0;
}

/** @brief Whether two scalars hold the same bits. */
template <class T>
bool sameBits(T a, T b) {
    // NOLINTNEXTLINE(bugprone-suspicious-memory-comparison): bit identity is the point (NaN payloads, signed zeros)
    return std::memcmp(&a, &b, sizeof(T)) == 0;
}

/** @brief Deterministic values in [-1, 1). */
template <class T>
std::vector<T> filled(std::size_t n, std::uint64_t seed) {
    std::vector<T> v(n);
    for (auto& x : v) {
        seed = (seed * 6364136223846793005ULL) + 1442695040888963407ULL;
        const double r = (static_cast<double>(seed >> 11) / static_cast<double>(1ULL << 53) * 2.0) - 1.0;
        if constexpr (std::is_same_v<T, std::complex<double>>) {
            seed = (seed * 6364136223846793005ULL) + 1442695040888963407ULL;
            x = {r, (static_cast<double>(seed >> 11) / static_cast<double>(1ULL << 53) * 2.0) - 1.0};
        } else {
            x = static_cast<T>(r);
        }
    }
    return v;
}

/**
 * @brief The Adapter's `lapack_complex_double`: netlib LAPACKE 3.12.1's lapack.h defines it as
 *        `double _Complex` in C, where the Adapter's entry points are compiled.
 *
 * A call through a pointer typed with `std::complex<double>` instead has the same layout and calling
 * convention but a different function type, which Clang's function-type check (UBSan `function`)
 * reports as undefined behaviour. So the parity calls use this type, and
 * asComplexC() converts the test's `std::complex<double>` data at the boundary.
 */
using ComplexC = double _Complex;

/** @brief A copy of `v` as the Adapter's complex type; both are two packed doubles, real first. */
std::vector<ComplexC> asComplexC(const std::vector<std::complex<double>>& v) {
    static_assert(sizeof(ComplexC) == sizeof(std::complex<double>) && alignof(ComplexC) == alignof(std::complex<double>));
    std::vector<ComplexC> out(v.size());
    std::memcpy(out.data(), v.data(), v.size() * sizeof(ComplexC));
    return out;
}

/** @brief Native LAPACKE and the Adapter over the reference Fortran LAPACK, for one width. */
template <class Int>
struct Pair {
    static constexpr IndexWidth width = sizeof(Int) == 4 ? IndexWidth::LP64 : IndexWidth::ILP64;
    void* ref = nullptr;
    void* native = nullptr;
    std::unique_ptr<lpk::FortranTable> table;

    Pair() {
        const char* ref_lib = sizeof(Int) == 4 ? BLASIUS_ADAPTER_REF_LP64 : BLASIUS_ADAPTER_REF_ILP64;
        const char* native_lib = sizeof(Int) == 4 ? BLASIUS_ADAPTER_NATIVE_LP64 : BLASIUS_ADAPTER_NATIVE_ILP64;
        // RTLD_NODELETE: the libraries stay mapped after dlclose, as BLASius keeps its providers.
        // Unloading the system OpenBLAS also unloaded its libgomp, orphaning what libgomp's
        // initialiser allocated; LeakSanitizer reported it with no module to suppress by.
        ref = dlopen(ref_lib, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
        native = dlopen(native_lib, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
        if (ref != nullptr) { table = std::make_unique<lpk::FortranTable>(width, cfg::FortranMangling{}, lpk::dlsymResolver(ref)); }
    }
    Pair(const Pair&) = delete;
    Pair& operator=(const Pair&) = delete;
    Pair(Pair&&) = delete;
    Pair& operator=(Pair&&) = delete;
    ~Pair() {
        table.reset();
        if (native != nullptr) { dlclose(native); }
        if (ref != nullptr) { dlclose(ref); }
    }
    [[nodiscard]] bool loaded() const { return (ref != nullptr) && (native != nullptr); }

    template <class Sig>
    Sig* nativeFn(const char* name) const {
        void* fn = dlsym(native, name);
        REQUIRE(fn != nullptr);
        return reinterpret_cast<Sig*>(fn);
    }
    template <class Sig>
    Sig* adapterFn(const char* name) const {
        REQUIRE(lpk::available(*table, name));
        auto* fn = lpk::entry(width, name);
        REQUIRE(fn != nullptr);
        return reinterpret_cast<Sig*>(fn);
    }
};

/** @brief Run every parity case at the width of `Int` against the reference and native libraries. */
template <class Int>
void runParity() {
    Pair<Int> p;
    if (!p.loaded()) { SKIP("reference/native LAPACK library not loadable for this width"); }
    // Debian and Ubuntu build their OpenBLAS without LAPACKE.
    if (dlsym(p.native, "LAPACKE_dgetrf") == nullptr) { SKIP("the native library has no LAPACKE"); }
    const lpk::BoundTable bound(*p.table);
    using Z = std::complex<double>;

    for (const int layout : {kColMajor, kRowMajor}) {
        const bool col = layout == kColMajor;
        INFO((col ? "column-major" : "row-major") << ", " << sizeof(Int) * 8 << "-bit lapack_int");

        {
            using Sig = Int(int, Int, Int, double*, Int, Int*, double*, Int);
            const Int n = 6;
            const Int nrhs = 3;
            const Int lda = n + 1;
            const Int ldb = (col ? n : nrhs) + 1;
            const auto a0 = filled<double>(static_cast<std::size_t>(lda) * static_cast<std::size_t>(n), 1);
            const auto b0 = filled<double>(static_cast<std::size_t>(ldb) * static_cast<std::size_t>(col ? nrhs : n), 2);
            auto a1 = a0;
            auto b1 = b0;
            auto a2 = a0;
            auto b2 = b0;
            std::vector<Int> ip1(n);
            std::vector<Int> ip2(n);
            const Int r1 = p.template nativeFn<Sig>("LAPACKE_dgesv")(layout, n, nrhs, a1.data(), lda, ip1.data(), b1.data(), ldb);
            const Int r2 = p.template adapterFn<Sig>("LAPACKE_dgesv")(layout, n, nrhs, a2.data(), lda, ip2.data(), b2.data(), ldb);
            INFO("dgesv");
            CHECK(r1 == 0);
            CHECK(r1 == r2);
            CHECK(sameBits(a1, a2));
            CHECK(sameBits(b1, b2));
            CHECK(ip1 == ip2);
        }
        {
            using Sig = Int(int, Int, Int, double*, Int, Int*);
            const Int m = 7;
            const Int n = 5;
            const Int lda = (col ? m : n) + 1;
            const auto a0 = filled<double>(static_cast<std::size_t>(lda) * static_cast<std::size_t>(col ? n : m), 3);
            auto a1 = a0;
            auto a2 = a0;
            std::vector<Int> ip1(n);
            std::vector<Int> ip2(n);
            const Int r1 = p.template nativeFn<Sig>("LAPACKE_dgetrf")(layout, m, n, a1.data(), lda, ip1.data());
            const Int r2 = p.template adapterFn<Sig>("LAPACKE_dgetrf")(layout, m, n, a2.data(), lda, ip2.data());
            INFO("dgetrf");
            CHECK(r1 == 0);
            CHECK(r1 == r2);
            CHECK(sameBits(a1, a2));
            CHECK(ip1 == ip2);
        }
        {
            using Sig = Int(int, char, char, Int, ComplexC*, Int, double*);
            const Int n = 6;
            const Int lda = n + 2;
            auto z0 = filled<Z>(static_cast<std::size_t>(lda) * static_cast<std::size_t>(n), 4);
            for (Int i = 0; i < n; ++i) {
                z0[(static_cast<std::size_t>(i) * static_cast<std::size_t>(lda)) + static_cast<std::size_t>(i)].imag(0.0);
            }
            const auto a0 = asComplexC(z0);
            for (const char uplo : {'U', 'L'}) {
                auto a1 = a0;
                auto a2 = a0;
                std::vector<double> w1(n);
                std::vector<double> w2(n);
                const Int r1 = p.template nativeFn<Sig>("LAPACKE_zheev")(layout, 'V', uplo, n, a1.data(), lda, w1.data());
                const Int r2 = p.template adapterFn<Sig>("LAPACKE_zheev")(layout, 'V', uplo, n, a2.data(), lda, w2.data());
                INFO("zheev uplo=" << uplo);
                CHECK(r1 == 0);
                CHECK(r1 == r2);
                CHECK(sameBits(a1, a2));
                CHECK(sameBits(w1, w2));
            }
        }
        {
            using Sig = Int(int, char, Int, Int, double*, Int, double*, double*, Int, double*, Int);
            const Int m = 7;
            const Int n = 5;
            const Int k = 5;
            const Int lda = (col ? m : n) + 1;
            const Int ldu = m + 1;
            const Int ldvt = n + 1;
            const auto a0 = filled<double>(static_cast<std::size_t>(lda) * static_cast<std::size_t>(col ? n : m), 5);
            for (const char jobz : {'A', 'S', 'N'}) {
                auto a1 = a0;
                auto a2 = a0;
                std::vector<double> s1(k);
                std::vector<double> s2(k);
                std::vector<double> u1(static_cast<std::size_t>(ldu * m));
                std::vector<double> u2 = u1;
                std::vector<double> vt1(static_cast<std::size_t>(ldvt * n));
                std::vector<double> vt2 = vt1;
                const Int r1 = p.template nativeFn<Sig>("LAPACKE_dgesdd")(layout, jobz, m, n, a1.data(), lda, s1.data(), u1.data(), ldu,
                                                                          vt1.data(), ldvt);
                const Int r2 = p.template adapterFn<Sig>("LAPACKE_dgesdd")(layout, jobz, m, n, a2.data(), lda, s2.data(), u2.data(), ldu,
                                                                           vt2.data(), ldvt);
                INFO("dgesdd jobz=" << jobz);
                CHECK(r1 == 0);
                CHECK(r1 == r2);
                CHECK(sameBits(a1, a2));
                CHECK(sameBits(s1, s2));
                CHECK(sameBits(u1, u2));
                CHECK(sameBits(vt1, vt2));
            }
        }
        {
            using Sig = Int(int, Int, Int, float*, Int, float*);
            const Int m = 7;
            const Int n = 5;
            const Int lda = (col ? m : n) + 1;
            const auto a0 = filled<float>(static_cast<std::size_t>(lda) * static_cast<std::size_t>(col ? n : m), 6);
            auto a1 = a0;
            auto a2 = a0;
            std::vector<float> t1(n);
            std::vector<float> t2(n);
            const Int r1 = p.template nativeFn<Sig>("LAPACKE_sgeqrf")(layout, m, n, a1.data(), lda, t1.data());
            const Int r2 = p.template adapterFn<Sig>("LAPACKE_sgeqrf")(layout, m, n, a2.data(), lda, t2.data());
            INFO("sgeqrf");
            CHECK(r1 == 0);
            CHECK(r1 == r2);
            CHECK(sameBits(a1, a2));
            CHECK(sameBits(t1, t2));
        }
        {
            using Sig = double(int, char, Int, Int, const double*, Int);
            const Int m = 7;
            const Int n = 5;
            const Int lda = (col ? m : n) + 1;
            const auto a0 = filled<double>(static_cast<std::size_t>(lda) * static_cast<std::size_t>(col ? n : m), 7);
            for (const char norm : {'M', 'O', '1', 'I', 'F'}) {
                const double v1 = p.template nativeFn<Sig>("LAPACKE_dlange")(layout, norm, m, n, a0.data(), lda);
                const double v2 = p.template adapterFn<Sig>("LAPACKE_dlange")(layout, norm, m, n, a0.data(), lda);
                INFO("dlange norm=" << norm);
                CHECK(v1 > 0.0);
                CHECK(sameBits(v1, v2));
            }
        }
    }
}

} // namespace

TEST_CASE("Adapter matches native LAPACKE bitwise, LP64", "[lapacke_adapter][parity]") { runParity<std::int32_t>(); }

TEST_CASE("Adapter matches native LAPACKE bitwise, ILP64", "[lapacke_adapter][parity]") { runParity<std::int64_t>(); }
