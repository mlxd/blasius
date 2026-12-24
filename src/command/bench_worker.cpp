// SPDX-License-Identifier: Apache-2.0
/**
 * @file bench_worker.cpp
 * @brief The blasius bench worker (see bench_worker.hpp): the workload, the
 *        timing loop and the report lines.
 */
#include "bench_worker.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#include "blasius/blasius.h"
#include "blasius/blasius_runtime.h"

namespace blasius::bench {
namespace {

using clock_type = std::chrono::steady_clock;

/** @brief CBLAS and LAPACKE column-major layout (the value both specs give it). */
constexpr int kColMajor = 102;
/** @brief CBLAS "no transpose". */
constexpr int kNoTrans = 111;
/** @brief The most repetitions of one cell. */
constexpr int kMaxReps = 25;

/**
 * @brief The prefixed BLASius entry points of one index width.
 *
 * @tparam Int blasius_int (LP64) or blasius_int64 (ILP64).
 */
template <class Int>
struct api;

/** @brief LP64: the `blasius_` names. */
template <>
struct api<blasius_int> {
    static constexpr auto dgemm = &blasius_cblas_dgemm;     /**< cblas_dgemm */
    static constexpr auto dgetrf = &blasius_LAPACKE_dgetrf; /**< LAPACKE_dgetrf */
    static constexpr auto dgeqrf = &blasius_LAPACKE_dgeqrf; /**< LAPACKE_dgeqrf */
    static constexpr auto dsyevd = &blasius_LAPACKE_dsyevd; /**< LAPACKE_dsyevd */
    static constexpr auto dgesdd = &blasius_LAPACKE_dgesdd; /**< LAPACKE_dgesdd */
};

/** @brief ILP64: the `blasius_..._64` names. */
template <>
struct api<blasius_int64> {
    static constexpr auto dgemm = &blasius_cblas_dgemm_64;     /**< cblas_dgemm_64 */
    static constexpr auto dgetrf = &blasius_LAPACKE_dgetrf_64; /**< LAPACKE_dgetrf_64 */
    static constexpr auto dgeqrf = &blasius_LAPACKE_dgeqrf_64; /**< LAPACKE_dgeqrf_64 */
    static constexpr auto dsyevd = &blasius_LAPACKE_dsyevd_64; /**< LAPACKE_dsyevd_64 */
    static constexpr auto dgesdd = &blasius_LAPACKE_dgesdd_64; /**< LAPACKE_dgesdd_64 */
};

/**
 * @brief The matrices of one cell: the pristine inputs and the buffers each
 *        call overwrites.
 *
 * @tparam Int The index integer of the width.
 */
template <class Int>
struct buffers {
    std::size_t n = 0;         /**< the matrix order */
    std::vector<double> a;     /**< a general n x n input, entries in [-1, 1) */
    std::vector<double> sym;   /**< a symmetric n x n input */
    std::vector<double> work;  /**< the copy a LAPACK call factors in place */
    std::vector<double> c;     /**< the dgemm output */
    std::vector<double> vec;   /**< tau, eigenvalues or singular values */
    std::vector<double> u, vt; /**< dgesdd's singular vectors */
    std::vector<Int> ipiv;     /**< dgetrf's pivots */

    /** @brief Fill every buffer for order `order`, from a fixed seed. */
    explicit buffers(std::size_t order) :
        n(order),
        a(order * order),
        sym(order * order),
        work(order * order),
        c(order * order),
        vec(order),
        u(order * order),
        vt(order * order),
        ipiv(order) {
        std::uint64_t state = 0x9E3779B97F4A7C15ULL;
        for (auto& x : a) {
            // A 64-bit LCG (Knuth's MMIX constants); the top 53 bits give a double in [0, 1).
            state = (state * 6364136223846793005ULL) + 1442695040888963407ULL;
            x = (static_cast<double>(state >> 11U) * 0x1.0p-53 * 2.0) - 1.0;
        }
        for (std::size_t j = 0; j < n; ++j) {
            for (std::size_t i = 0; i < n; ++i) {
                sym[i + (j * n)] = 0.5 * (a[i + (j * n)] + a[j + (i * n)]);
            }
        }
    }
};

/**
 * @brief Make one call of `routine` on fresh inputs, timing only the call.
 *
 * @tparam Int The index integer of the width.
 * @param routine A name from kRoutines.
 * @param b       The cell's buffers.
 * @param[out] seconds The call's wall time.
 * @return LAPACK's `info` (0 for dgemm).
 */
template <class Int>
Int time_once(std::string_view routine, buffers<Int>& b, double& seconds) {
    const auto n = static_cast<Int>(b.n);
    const bool lapack = routine != "dgemm";
    if (lapack) { std::ranges::copy(routine == "dsyevd" ? b.sym : b.a, b.work.begin()); }
    Int info = 0;
    const auto t0 = clock_type::now();
    if (routine == "dgemm") {
        api<Int>::dgemm(kColMajor, kNoTrans, kNoTrans, n, n, n, 1.0, b.a.data(), n, b.sym.data(), n, 0.0, b.c.data(), n);
    } else if (routine == "dgetrf") {
        info = api<Int>::dgetrf(kColMajor, n, n, b.work.data(), n, b.ipiv.data());
    } else if (routine == "dgeqrf") {
        info = api<Int>::dgeqrf(kColMajor, n, n, b.work.data(), n, b.vec.data());
    } else if (routine == "dsyevd") {
        info = api<Int>::dsyevd(kColMajor, 'V', 'U', n, b.work.data(), n, b.vec.data());
    } else {
        info = api<Int>::dgesdd(kColMajor, 'S', n, n, b.work.data(), n, b.vec.data(), b.u.data(), n, b.vt.data(), n);
    }
    seconds = std::chrono::duration<double>(clock_type::now() - t0).count();
    return info;
}

/** @brief Seconds from `now` until `deadline` (negative once it has passed). */
double seconds_until(clock_type::time_point deadline) { return std::chrono::duration<double>(deadline - clock_type::now()).count(); }

/**
 * @brief Time every cell of `job` at one width and print a line per cell.
 *
 * @tparam Int The index integer of the width.
 */
template <class Int>
void run_cells(const worker_job& job) {
    const auto deadline =
        clock_type::now() + std::chrono::duration_cast<clock_type::duration>(std::chrono::duration<double>(job.budget_seconds));
    std::size_t left = job.sizes.size() * job.routines.size();
    for (const long size : job.sizes) {
        buffers<Int> b(static_cast<std::size_t>(size));
        for (const auto& routine : job.routines) {
            const double remaining = seconds_until(deadline);
            if (remaining <= 0.0) { return; }
            const double share = remaining / static_cast<double>(left);
            --left;
            double best = 0.0;
            double spent = 0.0;
            Int info = 0;
            for (int rep = 0; rep < kMaxReps; ++rep) {
                double t = 0.0;
                info = time_once<Int>(routine, b, t);
                if (info != 0) { break; }
                best = rep == 0 ? t : std::min(best, t);
                spent += t;
                if (spent + t > share) { break; }
            }
            if (info != 0) {
                std::cout << "failed " << routine << ' ' << size << " info=" << static_cast<long long>(info) << '\n' << std::flush;
            } else {
                std::cout << "cell " << routine << ' ' << size << ' ' << std::setprecision(9) << best << '\n' << std::flush;
            }
        }
    }
}

/** @brief The last Warning or Error BLASius logged, kept by log_sink() so the report can say why a provider was unavailable. */
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the sink's only state; the worker is single-threaded
std::string g_last_warning;

/** @brief Keep the last Warning or Error, instead of printing it to stderr. */
void log_sink(void* /*user*/, const blasius_log_record* rec) {
    if (rec->level != BLASIUS_LOG_INFO && rec->message != nullptr) { g_last_warning = rec->message; }
}

/** @brief The `<status>: <detail>` text of a Slot that did not load its named provider. */
std::string why_unavailable(blasius_slot slot, blasius_status status) {
    std::string why = blasius_status_string(status);
    if (!g_last_warning.empty()) { return why + ": " + g_last_warning; }
    std::vector<char> buf(4096);
    blasius_slot_info info{};
    std::size_t needed = 0;
    if (blasius_get_slot_info(slot, &info, buf.data(), buf.size(), &needed) == BLASIUS_STATUS_BUFFER_TOO_SMALL) {
        buf.resize(needed);
        (void)blasius_get_slot_info(slot, &info, buf.data(), buf.size(), &needed);
    }
    if (info.last_failure != nullptr) { why += std::string(": ") + info.last_failure; }
    return why;
}

} // namespace

int run_worker(const worker_job& job) {
    // Warnings go to the report line, not stderr: a provider that is not
    // installed is an ordinary outcome here.
    (void)blasius_set_log("warning");
    (void)blasius_set_log_sink(&log_sink, nullptr);

    const blasius_slot slot = job.ilp64 ? BLASIUS_DENSE_ILP64 : BLASIUS_DENSE_LP64;
    std::array<blasius_slot_status, 4> loaded{};
    std::size_t n_loaded = 0;
    (void)blasius_load_all(loaded.data(), loaded.size(), &n_loaded);
    blasius_status status = BLASIUS_STATUS_NO_PROVIDER;
    for (std::size_t i = 0; i < n_loaded && i < loaded.size(); ++i) {
        if (loaded[i].slot == slot) { status = loaded[i].status; }
    }
    if (status != BLASIUS_STATUS_OK) {
        std::cout << "unavailable " << why_unavailable(slot, status) << "\ndone" << '\n' << std::flush;
        return 0;
    }

    std::vector<char> buf(4096);
    blasius_slot_info info{};
    std::size_t needed = 0;
    if (blasius_get_slot_info(slot, &info, buf.data(), buf.size(), &needed) == BLASIUS_STATUS_BUFFER_TOO_SMALL) {
        buf.resize(needed);
        (void)blasius_get_slot_info(slot, &info, buf.data(), buf.size(), &needed);
    }
    std::cout << "provider " << (info.provider_name != nullptr ? info.provider_name : "?") << '\t'
              << (info.library_path != nullptr ? info.library_path : "(built in)") << '\n'
              << std::flush;

    if (job.ilp64) {
        run_cells<blasius_int64>(job);
    } else {
        run_cells<blasius_int>(job);
    }
    std::cout << "done" << '\n' << std::flush;
    return 0;
}

} // namespace blasius::bench
