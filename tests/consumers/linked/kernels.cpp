// SPDX-License-Identifier: Apache-2.0
/**
 * @file kernels.cpp
 * @brief The `linked` stand-in's kernels library.
 *
 * On the wheel route this shared library links no BLAS at all: every routine is
 * an undefined <prefix>-named symbol, resolved through the program library that
 * links libblasius (DT_RPATH, so the path reaches this dependency too). On the
 * CMake route the same source links BLASius::blasius.
 */
#include "kernels.hpp"

#include <tuple>

namespace consumer {
namespace {

// A kernel: a direct call of the prefixed routine (a PLT call, as the pattern's
// kernels make), with the routine's own signature.
template <auto F>
struct Kernel;
template <class R, class... A, R (*F)(A...)>
struct Kernel<F> {
    static R call(A... args) { return F(args...); }
};

// Designated initialisers in declaration order: a reordered or misnamed entry
// does not compile, and the check below catches a missing one.
constexpr table kTable = {
    .cblas_strsm = &Kernel<&CONSUMER_SYM(cblas_strsm)>::call,
    .cblas_dtrsm = &Kernel<&CONSUMER_SYM(cblas_dtrsm)>::call,
    .cblas_ctrsm = &Kernel<&CONSUMER_SYM(cblas_ctrsm)>::call,
    .cblas_ztrsm = &Kernel<&CONSUMER_SYM(cblas_ztrsm)>::call,
    .LAPACKE_sgetrf = &Kernel<&CONSUMER_SYM(LAPACKE_sgetrf)>::call,
    .LAPACKE_dgetrf = &Kernel<&CONSUMER_SYM(LAPACKE_dgetrf)>::call,
    .LAPACKE_cgetrf = &Kernel<&CONSUMER_SYM(LAPACKE_cgetrf)>::call,
    .LAPACKE_zgetrf = &Kernel<&CONSUMER_SYM(LAPACKE_zgetrf)>::call,
    .LAPACKE_sgeqrf = &Kernel<&CONSUMER_SYM(LAPACKE_sgeqrf)>::call,
    .LAPACKE_dgeqrf = &Kernel<&CONSUMER_SYM(LAPACKE_dgeqrf)>::call,
    .LAPACKE_cgeqrf = &Kernel<&CONSUMER_SYM(LAPACKE_cgeqrf)>::call,
    .LAPACKE_zgeqrf = &Kernel<&CONSUMER_SYM(LAPACKE_zgeqrf)>::call,
    .LAPACKE_sorgqr = &Kernel<&CONSUMER_SYM(LAPACKE_sorgqr)>::call,
    .LAPACKE_dorgqr = &Kernel<&CONSUMER_SYM(LAPACKE_dorgqr)>::call,
    .LAPACKE_cungqr = &Kernel<&CONSUMER_SYM(LAPACKE_cungqr)>::call,
    .LAPACKE_zungqr = &Kernel<&CONSUMER_SYM(LAPACKE_zungqr)>::call,
    .LAPACKE_spotrf = &Kernel<&CONSUMER_SYM(LAPACKE_spotrf)>::call,
    .LAPACKE_dpotrf = &Kernel<&CONSUMER_SYM(LAPACKE_dpotrf)>::call,
    .LAPACKE_cpotrf = &Kernel<&CONSUMER_SYM(LAPACKE_cpotrf)>::call,
    .LAPACKE_zpotrf = &Kernel<&CONSUMER_SYM(LAPACKE_zpotrf)>::call,
    .LAPACKE_sgesdd = &Kernel<&CONSUMER_SYM(LAPACKE_sgesdd)>::call,
    .LAPACKE_dgesdd = &Kernel<&CONSUMER_SYM(LAPACKE_dgesdd)>::call,
    .LAPACKE_cgesdd = &Kernel<&CONSUMER_SYM(LAPACKE_cgesdd)>::call,
    .LAPACKE_zgesdd = &Kernel<&CONSUMER_SYM(LAPACKE_zgesdd)>::call,
    .LAPACKE_ssyevd = &Kernel<&CONSUMER_SYM(LAPACKE_ssyevd)>::call,
    .LAPACKE_dsyevd = &Kernel<&CONSUMER_SYM(LAPACKE_dsyevd)>::call,
    .LAPACKE_cheevd = &Kernel<&CONSUMER_SYM(LAPACKE_cheevd)>::call,
    .LAPACKE_zheevd = &Kernel<&CONSUMER_SYM(LAPACKE_zheevd)>::call,
    .LAPACKE_sgeev = &Kernel<&CONSUMER_SYM(LAPACKE_sgeev)>::call,
    .LAPACKE_dgeev = &Kernel<&CONSUMER_SYM(LAPACKE_dgeev)>::call,
    .LAPACKE_cgeev = &Kernel<&CONSUMER_SYM(LAPACKE_cgeev)>::call,
    .LAPACKE_zgeev = &Kernel<&CONSUMER_SYM(LAPACKE_zgeev)>::call,
    .LAPACKE_sgees = &Kernel<&CONSUMER_SYM(LAPACKE_sgees)>::call,
    .LAPACKE_dgees = &Kernel<&CONSUMER_SYM(LAPACKE_dgees)>::call,
    .LAPACKE_cgees = &Kernel<&CONSUMER_SYM(LAPACKE_cgees)>::call,
    .LAPACKE_zgees = &Kernel<&CONSUMER_SYM(LAPACKE_zgees)>::call,
    .LAPACKE_sgehrd = &Kernel<&CONSUMER_SYM(LAPACKE_sgehrd)>::call,
    .LAPACKE_dgehrd = &Kernel<&CONSUMER_SYM(LAPACKE_dgehrd)>::call,
    .LAPACKE_cgehrd = &Kernel<&CONSUMER_SYM(LAPACKE_cgehrd)>::call,
    .LAPACKE_zgehrd = &Kernel<&CONSUMER_SYM(LAPACKE_zgehrd)>::call,
    .LAPACKE_ssytrd = &Kernel<&CONSUMER_SYM(LAPACKE_ssytrd)>::call,
    .LAPACKE_dsytrd = &Kernel<&CONSUMER_SYM(LAPACKE_dsytrd)>::call,
    .LAPACKE_chetrd = &Kernel<&CONSUMER_SYM(LAPACKE_chetrd)>::call,
    .LAPACKE_zhetrd = &Kernel<&CONSUMER_SYM(LAPACKE_zhetrd)>::call,
    .LAPACKE_sorghr = &Kernel<&CONSUMER_SYM(LAPACKE_sorghr)>::call,
    .LAPACKE_dorghr = &Kernel<&CONSUMER_SYM(LAPACKE_dorghr)>::call,
    .LAPACKE_cunghr = &Kernel<&CONSUMER_SYM(LAPACKE_cunghr)>::call,
    .LAPACKE_zunghr = &Kernel<&CONSUMER_SYM(LAPACKE_zunghr)>::call,
    .LAPACKE_sorgtr = &Kernel<&CONSUMER_SYM(LAPACKE_sorgtr)>::call,
    .LAPACKE_dorgtr = &Kernel<&CONSUMER_SYM(LAPACKE_dorgtr)>::call,
    .LAPACKE_cungtr = &Kernel<&CONSUMER_SYM(LAPACKE_cungtr)>::call,
    .LAPACKE_zungtr = &Kernel<&CONSUMER_SYM(LAPACKE_zungtr)>::call,
};

static_assert(std::apply([](auto... f) { return ((kTable.*decltype(f)::member != nullptr) && ...); }, names),
              "every table member has a kernel");

} // namespace

extern "C" const table* consumer_kernels(void) { return &kTable; }

extern "C" void* consumer_bound_symbol(void) { return reinterpret_cast<void*>(&CONSUMER_SYM(LAPACKE_dgetrf)); }

} // namespace consumer
