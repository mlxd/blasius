// SPDX-License-Identifier: Apache-2.0
/**
 * @file blas_path.cpp
 * @brief The `loaded` stand-in, opt-in CBLAS path: what the pattern's opt-in BLAS build calls (not
 *        shipped in any wheel, but cheap to cover).
 *
 * The routines keep their stock names, as `#include <cblas.h>` gives them (the
 * prototypes are declared here rather than taken from any header), with LP64
 * `int` lengths. Linked through BLASius::compat, which settles the stock names
 * onto the prefixed libblasius symbols. No Consumer code is copied.
 */
#include <complex>
#include <cstdio>
#include <vector>

#include "../common/oracle.hpp"

extern "C" {
void cblas_cdotc_sub(int n, const void* x, int incx, const void* y, int incy, void* dotc);
void cblas_zdotc_sub(int n, const void* x, int incx, const void* y, int incy, void* dotc);
void cblas_caxpy(int n, const void* alpha, const void* x, int incx, void* y, int incy);
void cblas_zaxpy(int n, const void* alpha, const void* x, int incx, void* y, int incy);
}

using namespace oracle; // NOLINT(google-build-using-namespace)

namespace {

// inner_prod_conj: <v1, v2> with v1 conjugated, through ?dotc_sub. The pattern
// passes a size_t length into the int parameter.
template <class R>
std::complex<R> inner_prod_conj(const std::complex<R>* v1, const std::complex<R>* v2, std::size_t n) {
    std::complex<R> result;
    if constexpr (std::is_same_v<R, float>) {
        cblas_cdotc_sub(static_cast<int>(n), v1, 1, v2, 1, &result);
    } else {
        cblas_zdotc_sub(static_cast<int>(n), v1, 1, v2, 1, &result);
    }
    return result;
}

// scale_and_add: y += a * x, through ?axpy.
template <class R>
void scale_and_add(std::size_t n, std::complex<R> a, const std::complex<R>* x, std::complex<R>* y) {
    if constexpr (std::is_same_v<R, float>) {
        cblas_caxpy(static_cast<int>(n), &a, x, 1, y, 1);
    } else {
        cblas_zaxpy(static_cast<int>(n), &a, x, 1, y, 1);
    }
}

template <class R>
int check(const char* prec) {
    using T = std::complex<R>;
    int failures = 0;
    for (const std::size_t n : {std::size_t{16}, std::size_t{1} << 14}) { // a few qubits, and 14
        Rng rng(n + sizeof(R));
        std::vector<T> x(n);
        std::vector<T> y(n);
        for (std::size_t i = 0; i < n; ++i) {
            x[i] = rng.scalar<T>();
            y[i] = rng.scalar<T>();
        }
        std::complex<double> want;
        double nx = 0;
        double ny = 0;
        for (std::size_t i = 0; i < n; ++i) {
            want += std::conj(std::complex<double>(x[i])) * std::complex<double>(y[i]);
            nx += std::norm(std::complex<double>(x[i]));
            ny += std::norm(std::complex<double>(y[i]));
        }
        const double tol = kResidual * static_cast<double>(n) * eps<T>();
        Check c(std::string(prec) + "dotc_sub/" + prec + "axpy");
        const T got = inner_prod_conj<R>(x.data(), y.data(), n);
        c.bound("dotc", std::abs(std::complex<double>(got) - want), tol * std::sqrt(nx * ny));

        const T a(R(0.75), R(-0.5));
        std::vector<T> z = y;
        scale_and_add<R>(n, a, x.data(), z.data());
        double err = 0;
        double scale = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const std::complex<double> e = std::complex<double>(a) * std::complex<double>(x[i]) + std::complex<double>(y[i]);
            err += std::norm(std::complex<double>(z[i]) - e);
            scale += std::norm(e);
        }
        c.bound("axpy", std::sqrt(err), kResidual * eps<T>() * std::sqrt(scale));
        std::printf("%s %s n=%zu\n", c.ok() ? "PASS" : "FAIL", c.name().c_str(), n);
        failures += c.ok() ? 0 : 1;
    }
    return failures;
}

} // namespace

int main() {
    const int failures = check<float>("c") + check<double>("z");
    std::printf("SUMMARY loaded-cblas routines=4 failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
