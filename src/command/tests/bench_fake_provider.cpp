// SPDX-License-Identifier: Apache-2.0
/**
 * @file bench_fake_provider.cpp
 * @brief Test-fixture provider of known speed for the tests of the `blasius` command.
 *
 * The tests copy it into a fake filesystem under a provider's file name
 * (`libmkl_rt.so.3` under `$MKLROOT/lib`, `libflame.so` under
 * `$AOCL_ROOT/lib_LP64`, on aarch64 `libarmpl_lp64_mp.so` under
 * `$ARMPL_DIR/lib`, `libopenblas.so.0` on `LD_LIBRARY_PATH`), so
 * discovery finds it for that word and `blasius` really loads (and `blasius
 * bench` times) it. The copy learns which word it stands for from its own file name.
 *
 * - **Known speed.** Each routine the bench times (cblas_dgemm and the
 *   LAPACKE dgetrf, dgeqrf, dsyevd, dgesdd) busy-waits
 *   `BENCH_FAKE_US_<WORD>` microseconds (WORD upper-cased: MKL, AOCL, ARMPL,
 *   OPENBLAS) and returns success, whatever the matrix size.
 * - **What it saw.** When `BENCH_FAKE_REPORT` names a file, loading appends
 *   one line: the word, the process id and the three thread variables
 *   `blasius bench` may set (`-` when unset).
 * - **A crash.** When `BENCH_FAKE_CRASH` names the word, loading aborts.
 *
 * Built twice: plain LP64 names only, and with `FAKE_WITH_64` also MKL's
 * `_64` ILP64 names.
 */
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <dlfcn.h>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <unistd.h>

#include "secure_env.hpp"

namespace {

using i64 = long long;
using blasius::config::secure_env;

/** @brief The word this copy stands for, from its file name; "unknown" when no rule matches. */
std::string_view fakeWord() {
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&fakeWord), &info) == 0 || info.dli_fname == nullptr) { return "unknown"; }
    std::string_view base = info.dli_fname;
    base.remove_prefix(base.rfind('/') + 1); // npos + 1 is 0
    if (base.starts_with("libmkl")) { return "mkl"; }
    if (base.starts_with("libflame")) { return "aocl"; }
    if (base.starts_with("libopenblas")) { return "openblas"; }
    if (base.starts_with("libarmpl")) { return "armpl"; }
    return "unknown";
}

/** @brief The busy-wait per call (BENCH_FAKE_US_<WORD>, in microseconds; 0 when unset). */
std::chrono::microseconds g_cost{0};

/** @brief The value of `name` for the report, or "-" when unset. */
const char* envOrDash(const char* name) {
    const char* v = secure_env(name);
    return v != nullptr ? v : "-";
}

/** @brief Read the cost and append the report line at load. */
[[gnu::constructor]] void fakeInit() {
    const std::string_view word = fakeWord();
    std::string var = "BENCH_FAKE_US_";
    std::ranges::transform(word, std::back_inserter(var), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    if (const char* cost = secure_env(var.c_str()); cost != nullptr) { g_cost = std::chrono::microseconds{std::strtol(cost, nullptr, 10)}; }

    const char* crash = secure_env("BENCH_FAKE_CRASH");
    if (crash != nullptr && word == crash) { std::abort(); }

    const char* report = secure_env("BENCH_FAKE_REPORT");
    if (report == nullptr || *report == '\0') { return; }
    std::ofstream out(report, std::ios::app);
    out << word << " pid=" << getpid() << " OPENBLAS_NUM_THREADS=" << envOrDash("OPENBLAS_NUM_THREADS")
        << " MKL_NUM_THREADS=" << envOrDash("MKL_NUM_THREADS") << " OMP_NUM_THREADS=" << envOrDash("OMP_NUM_THREADS") << '\n';
}

/** @brief Spin for the configured cost: wall time, so a slow host only lengthens it. */
void spin() {
    const auto end = std::chrono::steady_clock::now() + g_cost;
    while (std::chrono::steady_clock::now() < end) {}
}

/** @brief The dot product, whatever the width. */
double dot(i64 n, const double* x, i64 incx, const double* y, i64 incy) {
    double acc = 0.0;
    for (i64 i = 0; i < n; ++i) {
        acc += x[i * incx] * y[i * incy];
    }
    return acc;
}

} // namespace

extern "C" {

/* LP64: the plain names. cblas_ddot is what the load check calls; it does not spin. */

double cblas_ddot(int n, const double* x, int incx, const double* y, int incy) { return dot(n, x, incx, y, incy); }

void cblas_dgemm(int /*order*/, int /*ta*/, int /*tb*/, int /*m*/, int /*n*/, int /*k*/, double /*alpha*/, const double* /*a*/, int /*lda*/,
                 const double* /*b*/, int /*ldb*/, double /*beta*/, double* /*c*/, int /*ldc*/) {
    spin();
}

int LAPACKE_dgetrf(int /*layout*/, int /*m*/, int /*n*/, double* /*a*/, int /*lda*/, int* /*ipiv*/) {
    spin();
    return 0;
}

int LAPACKE_dgeqrf(int /*layout*/, int /*m*/, int /*n*/, double* /*a*/, int /*lda*/, double* /*tau*/) {
    spin();
    return 0;
}

int LAPACKE_dsyevd(int /*layout*/, char /*jobz*/, char /*uplo*/, int /*n*/, double* /*a*/, int /*lda*/, double* /*w*/) {
    spin();
    return 0;
}

int LAPACKE_dgesdd(int /*layout*/, char /*jobz*/, int /*m*/, int /*n*/, double* /*a*/, int /*lda*/, double* /*s*/, double* /*u*/,
                   int /*ldu*/, double* /*vt*/, int /*ldvt*/) {
    spin();
    return 0;
}

#ifdef FAKE_WITH_64
/* ILP64: MKL's `_64` names. */

double cblas_ddot_64(i64 n, const double* x, i64 incx, const double* y, i64 incy) { return dot(n, x, incx, y, incy); }

void cblas_dgemm_64(int /*order*/, int /*ta*/, int /*tb*/, i64 /*m*/, i64 /*n*/, i64 /*k*/, double /*alpha*/, const double* /*a*/,
                    i64 /*lda*/, const double* /*b*/, i64 /*ldb*/, double /*beta*/, double* /*c*/, i64 /*ldc*/) {
    spin();
}

i64 LAPACKE_dgetrf_64(int /*layout*/, i64 /*m*/, i64 /*n*/, double* /*a*/, i64 /*lda*/, i64* /*ipiv*/) {
    spin();
    return 0;
}

i64 LAPACKE_dgeqrf_64(int /*layout*/, i64 /*m*/, i64 /*n*/, double* /*a*/, i64 /*lda*/, double* /*tau*/) {
    spin();
    return 0;
}

i64 LAPACKE_dsyevd_64(int /*layout*/, char /*jobz*/, char /*uplo*/, i64 /*n*/, double* /*a*/, i64 /*lda*/, double* /*w*/) {
    spin();
    return 0;
}

i64 LAPACKE_dgesdd_64(int /*layout*/, char /*jobz*/, i64 /*m*/, i64 /*n*/, double* /*a*/, i64 /*lda*/, double* /*s*/, double* /*u*/,
                      i64 /*ldu*/, double* /*vt*/, i64 /*ldvt*/) {
    spin();
    return 0;
}
#endif

} // extern "C"
