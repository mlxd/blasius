// SPDX-License-Identifier: Apache-2.0
/**
 * @file loader.cpp
 * @brief The `loaded` stand-in: a runtime-load binding (the pattern in
 *        docs/findings/consumer-call-patterns.md; no Consumer code is copied), moved to BLASius
 *        as ADR 0010 describes.
 *
 * - A process-wide loader singleton dlopens the library
 *   once with RTLD_LAZY | RTLD_NODELETE (local scope). Given a path (what Python
 *   passes from blasius.get_library()) it opens that; given none it opens the
 *   bare SONAME and relies on this object's own RUNPATH into the installed
 *   package, as a Consumer wheel's rpath does.
 * - The routines are fetched by dlsym under their BLASius names,
 *   blasius_LAPACKE_cheev_work and blasius_LAPACKE_zheev_work, and called the
 *   way the pattern calls Fortran ?heev_ to diagonalise a Hermitian matrix: the
 *   row-major input is
 *   transposed by hand into column-major, a workspace query (lwork = -1), then
 *   the real call with jobz = 'V', uplo = 'L', LAPACK_COL_MAJOR.
 *
 * This library links no BLAS. Exports:
 *   int loaded_run(const char *path, const char *compare)
 *       0 when every check passes. path: null or empty opens CONSUMER_BLAS_SONAME.
 *       compare: an independent LP64 provider whose Fortran cheev_/zheev_ (what
 *       the pattern calls before it moves to BLASius) is compared on the eigenvalues; null, empty or
 *       absent skips the comparison.
 *   void *loaded_bound_symbol(void)   the dlsym'd blasius_LAPACKE_cheev_work
 */
#include <complex>
#include <cstdio>
#include <dlfcn.h>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "../common/oracle.hpp"

#ifndef CONSUMER_BLAS_SONAME
#error "CONSUMER_BLAS_SONAME (the libblasius SONAME, e.g. \"libblasius.so.0.1\") must be defined"
#endif

using namespace oracle; // NOLINT(google-build-using-namespace)

namespace {

constexpr int LAPACK_COL_MAJOR = 102;

class SharedLibLoader {
  public:
    explicit SharedLibLoader(const std::string& name) : handle_(dlopen(name.c_str(), RTLD_LAZY | RTLD_NODELETE)), name_(name) {
        if (handle_ == nullptr) {
            const char* err = dlerror();
            error_ = err ? err : "dlopen failed";
        }
    }
    SharedLibLoader(const SharedLibLoader&) = delete;
    SharedLibLoader& operator=(const SharedLibLoader&) = delete;
    SharedLibLoader(SharedLibLoader&&) = delete;
    SharedLibLoader& operator=(SharedLibLoader&&) = delete;
    ~SharedLibLoader() = default; // RTLD_NODELETE: never unloaded

    bool ok() const { return handle_ != nullptr; }
    const std::string& error() const { return error_; }
    const std::string& name() const { return name_; }
    void* getSymbol(const char* symbol) const { return handle_ ? dlsym(handle_, symbol) : nullptr; }

  private:
    void* handle_;
    std::string name_;
    std::string error_;
};

// One loader per process: the first request decides what is opened.
class BlasLoader {
  public:
    static const SharedLibLoader& instance(const char* path) {
        static const SharedLibLoader loader(path != nullptr && *path != '\0' ? std::string(path) : std::string(CONSUMER_BLAS_SONAME));
        return loader;
    }
};

template <class R>
using heev_work_fn = int (*)(int, char, char, int, std::complex<R>*, int, R*, std::complex<R>*, int, R*);
// The Fortran routine the pattern binds against scipy-openblas (scipy_?heev_), here unprefixed.
template <class R>
using heev_fortran_fn = void (*)(const char*, const char*, const int*, std::complex<R>*, const int*, R*, std::complex<R>*, const int*, R*,
                                 int*, std::size_t, std::size_t);

void* g_bound = nullptr;

// The diagonalisation, moved to LAPACKE_?heev_work: eigenvalues and eigenvectors (columns,
// column-major) of the Hermitian matrix `ah` given row-major.
template <class R>
int diagonalize(heev_work_fn<R> heev, int n, const std::vector<std::complex<R>>& ah, std::vector<R>& w, std::vector<std::complex<R>>& v) {
    v.assign(static_cast<std::size_t>(n) * n, {});
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            v[static_cast<std::size_t>(j) * n + i] = ah[static_cast<std::size_t>(i) * n + j];
        }
    }
    w.assign(n, R(0));
    std::vector<R> rwork(std::max(1, 3 * n - 2));
    std::complex<R> query;
    int info = heev(LAPACK_COL_MAJOR, 'V', 'L', n, v.data(), n, w.data(), &query, -1, rwork.data());
    if (info != 0) { return info; }
    const int lwork = static_cast<int>(query.real());
    std::vector<std::complex<R>> work(std::max(1, lwork));
    return heev(LAPACK_COL_MAJOR, 'V', 'L', n, v.data(), n, w.data(), work.data(), lwork, rwork.data());
}

template <class R>
std::vector<std::complex<R>> hermitian_row_major(int n) {
    Rng rng(n * 7919 + sizeof(R));
    const Mat<std::complex<R>> h = hermitian<std::complex<R>>(n, rng);
    std::vector<std::complex<R>> out(static_cast<std::size_t>(n) * n);
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            out[static_cast<std::size_t>(i) * n + j] = h(i, j);
        }
    }
    return out;
}

template <class R>
bool check_heev(const char* name, heev_work_fn<R> heev, int n, std::vector<R>& w_out) {
    using T = std::complex<R>;
    Check c(name);
    const std::vector<T> ah = hermitian_row_major<R>(n);
    std::vector<R> w;
    std::vector<T> v;
    const int info = diagonalize<R>(heev, n, ah, w, v);
    c.expect("info == 0", info == 0);
    Mat<T> a(n, n);
    Mat<T> vm(n, n);
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            a(i, j) = ah[static_cast<std::size_t>(i) * n + j];
            vm(i, j) = v[static_cast<std::size_t>(j) * n + i];
        }
    }
    Mat<T> vl = vm;
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            vl(i, j) *= w[j];
        }
        c.expect("eigenvalues ascending", j == 0 || w[j] >= w[j - 1]);
    }
    const double tol = kResidual * n * eps<T>();
    c.bound("A V = V L", norm(sub(mul(a, vm), vl)), tol * norm(a));
    c.bound("V^H V = I", orthonormality(vm), tol * std::sqrt(n));
    std::printf("%s %s n=%d\n", c.ok() ? "PASS" : "FAIL", name, n);
    Invariants inv;
    for (const R x : w) {
        inv.add(x);
    }
    std::printf("VALUE %s n=%d %s\n", name, n, format(inv).c_str());
    w_out = w;
    return c.ok();
}

// The eigenvalues through the comparison provider's Fortran ?heev_.
template <class R>
bool compare_heev(heev_fortran_fn<R> f, const char* name, int n, const std::vector<R>& w_blasius) {
    using T = std::complex<R>;
    std::vector<T> v(static_cast<std::size_t>(n) * n);
    const std::vector<T> ah = hermitian_row_major<R>(n);
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            v[static_cast<std::size_t>(j) * n + i] = ah[static_cast<std::size_t>(i) * n + j];
        }
    }
    std::vector<R> w(n);
    std::vector<R> rwork(std::max(1, 3 * n - 2));
    T query;
    int lwork = -1;
    int info = 0;
    f("V", "L", &n, v.data(), &n, w.data(), &query, &lwork, rwork.data(), &info, 1, 1);
    lwork = static_cast<int>(query.real());
    std::vector<T> work(std::max(1, lwork));
    f("V", "L", &n, v.data(), &n, w.data(), work.data(), &lwork, rwork.data(), &info, 1, 1);
    double gap = 0;
    double scale = 1;
    for (int j = 0; j < n; ++j) {
        gap = std::max(gap, static_cast<double>(std::abs(w[j] - w_blasius[j])));
        scale = std::max(scale, static_cast<double>(std::abs(w[j])));
    }
    const double tol = 4 * kResidual * n * eps<T>() * scale;
    const bool ok = info == 0 && gap <= tol;
    std::printf("COMPARE %s %s n=%d (scaled gap %.3g)\n", ok ? "PASS" : "FAIL", name, n, gap / tol);
    return ok;
}

} // namespace

extern "C" void* loaded_bound_symbol(void) { return g_bound; }

extern "C" int loaded_run(const char* path, const char* compare) {
    const SharedLibLoader& lib = BlasLoader::instance(path);
    if (!lib.ok()) {
        std::printf("FAIL loader: dlopen(%s): %s\n", lib.name().c_str(), lib.error().c_str());
        std::fflush(stdout);
        return 1;
    }
    std::printf("LOADED %s\n", lib.name().c_str());
    auto* cheev = reinterpret_cast<heev_work_fn<float>>(lib.getSymbol("blasius_LAPACKE_cheev_work"));
    auto* zheev = reinterpret_cast<heev_work_fn<double>>(lib.getSymbol("blasius_LAPACKE_zheev_work"));
    if (cheev == nullptr || zheev == nullptr) {
        std::printf("FAIL loader: blasius_LAPACKE_?heev_work not found in %s\n", lib.name().c_str());
        std::fflush(stdout);
        return 1;
    }
    g_bound = reinterpret_cast<void*>(cheev);
    int failures = 0;
    std::vector<float> wc[2];
    std::vector<double> wz[2];
    const int sizes[2] = {4, 8}; // Hermitian observables on 2 and 3 qubits
    for (int k = 0; k < 2; ++k) {
        failures += check_heev<float>("cheev_work", cheev, sizes[k], wc[k]) ? 0 : 1;
        failures += check_heev<double>("zheev_work", zheev, sizes[k], wz[k]) ? 0 : 1;
    }

    struct stat st{};
    if (compare == nullptr || *compare == '\0' || stat(compare, &st) != 0) {
        std::printf("COMPARE skipped: no comparison provider%s%s\n", compare && *compare ? " at " : "", compare && *compare ? compare : "");
    } else if (void* h = dlopen(compare, RTLD_NOW | RTLD_LOCAL); h == nullptr) {
        std::printf("COMPARE skipped: dlopen(%s) failed: %s\n", compare, dlerror());
    } else {
        auto* fc = reinterpret_cast<heev_fortran_fn<float>>(dlsym(h, "cheev_"));
        auto* fz = reinterpret_cast<heev_fortran_fn<double>>(dlsym(h, "zheev_"));
        if (fc == nullptr || fz == nullptr) {
            std::printf("COMPARE skipped: %s lacks cheev_/zheev_\n", compare);
        } else {
            for (int k = 0; k < 2; ++k) {
                failures += compare_heev<float>(fc, "cheev_", sizes[k], wc[k]) ? 0 : 1;
                failures += compare_heev<double>(fz, "zheev_", sizes[k], wz[k]) ? 0 : 1;
            }
            std::printf("COMPARE done: against %s\n", compare);
        }
    }
    std::printf("SUMMARY loaded routines=2 failures=%d\n", failures);
    std::fflush(stdout);
    return failures;
}
