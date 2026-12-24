// SPDX-License-Identifier: Apache-2.0
/**
 * @file kernels.hpp
 * @brief The `linked` stand-in: the routine surface of a kernels library that declares the
 *        routines itself (the pattern in docs/findings/consumer-call-patterns.md; no Consumer
 *        code is copied).
 *
 * Like such a Consumer, it includes neither cblas.h nor lapacke.h: the
 * CBLAS/LAPACKE enum values are copied in, `lapack_int` is `int` (LP64), and
 * the prototypes are declared here under a prefix macro. Against
 * scipy-openblas32 that macro is `scipy_`; against BLASius it is `blasius_`.
 */
#pragma once

#include <complex>
#include <cstddef>
#include <string_view>
#include <tuple>

/**
 * @brief CONSUMER_SYM(name): @p name with the symbol prefix CONSUMER_SYMBOL_PREFIX (`blasius_` by default).
 *
 * The one macro here, and deliberately so: it copies the Consumer's own prefix
 * switch (`scipy_` for scipy-openblas, `blasius_` for BLASius), and C++ cannot
 * compose an identifier, so an extern "C" name can only be formed by token
 * pasting. It is used for nothing but the declared names; CONSUMER_PASTE and
 * CONSUMER_PASTE2 are its helpers.
 */
#ifndef CONSUMER_SYMBOL_PREFIX
#define CONSUMER_SYMBOL_PREFIX blasius_
#endif
#define CONSUMER_PASTE2(a, b) a##b
#define CONSUMER_PASTE(a, b)  CONSUMER_PASTE2(a, b)
#define CONSUMER_SYM(name)    CONSUMER_PASTE(CONSUMER_SYMBOL_PREFIX, name)

namespace consumer {

// Copied enum values (CBLAS and LAPACKE), as the pattern does. They stay
// int-sized: the routines take them where cblas.h passes an int-sized enum.
// NOLINTBEGIN(performance-enum-size)
enum CBLAS_ORDER { CblasRowMajor = 101, CblasColMajor = 102 };
enum CBLAS_TRANSPOSE { CblasNoTrans = 111, CblasTrans = 112, CblasConjTrans = 113 };
enum CBLAS_UPLO { CblasUpper = 121, CblasLower = 122 };
enum CBLAS_DIAG { CblasNonUnit = 131, CblasUnit = 132 };
enum CBLAS_SIDE { CblasLeft = 141, CblasRight = 142 };
// NOLINTEND(performance-enum-size)
/** @brief LAPACKE's layout values, copied as the pattern does. */
inline constexpr int LAPACK_ROW_MAJOR = 101;
inline constexpr int LAPACK_COL_MAJOR = 102;

/** @brief LAPACKE's integer, LP64 as the pattern builds it; cf and cd are its complex types. */
using lapack_int = int;
using cf = std::complex<float>;
using cd = std::complex<double>;
/**
 * @brief LAPACKE's LAPACK_?_SELECT2 / LAPACK_?_SELECT1.
 *
 * (The pattern declares a `bool(*)(T, T)` here; its kernels always pass nullptr.)
 */
using sel_s = lapack_int (*)(const float*, const float*);
using sel_d = lapack_int (*)(const double*, const double*);
using sel_c = lapack_int (*)(const cf*);
using sel_z = lapack_int (*)(const cd*);

// The prototypes (C linkage, so the namespace does not enter the symbol name).
extern "C" {
/** @brief The pattern's 44 routines (and the Q-builders below), under the CONSUMER_SYMBOL_PREFIX names. */
void CONSUMER_SYM(cblas_strsm)(CBLAS_ORDER, CBLAS_SIDE, CBLAS_UPLO, CBLAS_TRANSPOSE, CBLAS_DIAG, int, int, float, const float*, int, float*,
                               int);
void CONSUMER_SYM(cblas_dtrsm)(CBLAS_ORDER, CBLAS_SIDE, CBLAS_UPLO, CBLAS_TRANSPOSE, CBLAS_DIAG, int, int, double, const double*, int,
                               double*, int);
void CONSUMER_SYM(cblas_ctrsm)(CBLAS_ORDER, CBLAS_SIDE, CBLAS_UPLO, CBLAS_TRANSPOSE, CBLAS_DIAG, int, int, const void*, const void*, int,
                               void*, int);
void CONSUMER_SYM(cblas_ztrsm)(CBLAS_ORDER, CBLAS_SIDE, CBLAS_UPLO, CBLAS_TRANSPOSE, CBLAS_DIAG, int, int, const void*, const void*, int,
                               void*, int);
lapack_int CONSUMER_SYM(LAPACKE_sgetrf)(int, lapack_int, lapack_int, float*, lapack_int, lapack_int*);
lapack_int CONSUMER_SYM(LAPACKE_dgetrf)(int, lapack_int, lapack_int, double*, lapack_int, lapack_int*);
lapack_int CONSUMER_SYM(LAPACKE_cgetrf)(int, lapack_int, lapack_int, cf*, lapack_int, lapack_int*);
lapack_int CONSUMER_SYM(LAPACKE_zgetrf)(int, lapack_int, lapack_int, cd*, lapack_int, lapack_int*);
lapack_int CONSUMER_SYM(LAPACKE_sgeqrf)(int, lapack_int, lapack_int, float*, lapack_int, float*);
lapack_int CONSUMER_SYM(LAPACKE_dgeqrf)(int, lapack_int, lapack_int, double*, lapack_int, double*);
lapack_int CONSUMER_SYM(LAPACKE_cgeqrf)(int, lapack_int, lapack_int, cf*, lapack_int, cf*);
lapack_int CONSUMER_SYM(LAPACKE_zgeqrf)(int, lapack_int, lapack_int, cd*, lapack_int, cd*);
lapack_int CONSUMER_SYM(LAPACKE_sorgqr)(int, lapack_int, lapack_int, lapack_int, float*, lapack_int, const float*);
lapack_int CONSUMER_SYM(LAPACKE_dorgqr)(int, lapack_int, lapack_int, lapack_int, double*, lapack_int, const double*);
lapack_int CONSUMER_SYM(LAPACKE_cungqr)(int, lapack_int, lapack_int, lapack_int, cf*, lapack_int, const cf*);
lapack_int CONSUMER_SYM(LAPACKE_zungqr)(int, lapack_int, lapack_int, lapack_int, cd*, lapack_int, const cd*);
lapack_int CONSUMER_SYM(LAPACKE_spotrf)(int, char, lapack_int, float*, lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_dpotrf)(int, char, lapack_int, double*, lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_cpotrf)(int, char, lapack_int, cf*, lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_zpotrf)(int, char, lapack_int, cd*, lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_sgesdd)(int, char, lapack_int, lapack_int, float*, lapack_int, float*, float*, lapack_int, float*,
                                        lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_dgesdd)(int, char, lapack_int, lapack_int, double*, lapack_int, double*, double*, lapack_int, double*,
                                        lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_cgesdd)(int, char, lapack_int, lapack_int, cf*, lapack_int, float*, cf*, lapack_int, cf*, lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_zgesdd)(int, char, lapack_int, lapack_int, cd*, lapack_int, double*, cd*, lapack_int, cd*, lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_ssyevd)(int, char, char, lapack_int, float*, lapack_int, float*);
lapack_int CONSUMER_SYM(LAPACKE_dsyevd)(int, char, char, lapack_int, double*, lapack_int, double*);
lapack_int CONSUMER_SYM(LAPACKE_cheevd)(int, char, char, lapack_int, cf*, lapack_int, float*);
lapack_int CONSUMER_SYM(LAPACKE_zheevd)(int, char, char, lapack_int, cd*, lapack_int, double*);
lapack_int CONSUMER_SYM(LAPACKE_sgeev)(int, char, char, lapack_int, float*, lapack_int, float*, float*, float*, lapack_int, float*,
                                       lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_dgeev)(int, char, char, lapack_int, double*, lapack_int, double*, double*, double*, lapack_int, double*,
                                       lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_cgeev)(int, char, char, lapack_int, cf*, lapack_int, cf*, cf*, lapack_int, cf*, lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_zgeev)(int, char, char, lapack_int, cd*, lapack_int, cd*, cd*, lapack_int, cd*, lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_sgees)(int, char, char, sel_s, lapack_int, float*, lapack_int, lapack_int*, float*, float*, float*,
                                       lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_dgees)(int, char, char, sel_d, lapack_int, double*, lapack_int, lapack_int*, double*, double*, double*,
                                       lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_cgees)(int, char, char, sel_c, lapack_int, cf*, lapack_int, lapack_int*, cf*, cf*, lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_zgees)(int, char, char, sel_z, lapack_int, cd*, lapack_int, lapack_int*, cd*, cd*, lapack_int);
lapack_int CONSUMER_SYM(LAPACKE_sgehrd)(int, lapack_int, lapack_int, lapack_int, float*, lapack_int, float*);
lapack_int CONSUMER_SYM(LAPACKE_dgehrd)(int, lapack_int, lapack_int, lapack_int, double*, lapack_int, double*);
lapack_int CONSUMER_SYM(LAPACKE_cgehrd)(int, lapack_int, lapack_int, lapack_int, cf*, lapack_int, cf*);
lapack_int CONSUMER_SYM(LAPACKE_zgehrd)(int, lapack_int, lapack_int, lapack_int, cd*, lapack_int, cd*);
lapack_int CONSUMER_SYM(LAPACKE_ssytrd)(int, char, lapack_int, float*, lapack_int, float*, float*, float*);
lapack_int CONSUMER_SYM(LAPACKE_dsytrd)(int, char, lapack_int, double*, lapack_int, double*, double*, double*);
lapack_int CONSUMER_SYM(LAPACKE_chetrd)(int, char, lapack_int, cf*, lapack_int, float*, float*, cf*);
lapack_int CONSUMER_SYM(LAPACKE_zhetrd)(int, char, lapack_int, cd*, lapack_int, double*, double*, cd*);
// The Q-builders the oracle needs for gehrd/sytrd/hetrd, called through the same binding.
lapack_int CONSUMER_SYM(LAPACKE_sorghr)(int, lapack_int, lapack_int, lapack_int, float*, lapack_int, const float*);
lapack_int CONSUMER_SYM(LAPACKE_dorghr)(int, lapack_int, lapack_int, lapack_int, double*, lapack_int, const double*);
lapack_int CONSUMER_SYM(LAPACKE_cunghr)(int, lapack_int, lapack_int, lapack_int, cf*, lapack_int, const cf*);
lapack_int CONSUMER_SYM(LAPACKE_zunghr)(int, lapack_int, lapack_int, lapack_int, cd*, lapack_int, const cd*);
lapack_int CONSUMER_SYM(LAPACKE_sorgtr)(int, char, lapack_int, float*, lapack_int, const float*);
lapack_int CONSUMER_SYM(LAPACKE_dorgtr)(int, char, lapack_int, double*, lapack_int, const double*);
lapack_int CONSUMER_SYM(LAPACKE_cungtr)(int, char, lapack_int, cf*, lapack_int, const cf*);
lapack_int CONSUMER_SYM(LAPACKE_zungtr)(int, char, lapack_int, cd*, lapack_int, const cd*);
}

/**
 * @brief The kernels' entry table: one pointer per routine, each typed after its prototype.
 *
 * The kernels library fills it with forwarders that call the prefixed symbols; the optional
 * comparison fills it by dlsym from another provider, through `names`.
 */
struct table {
    decltype(&CONSUMER_SYM(cblas_strsm)) cblas_strsm;
    decltype(&CONSUMER_SYM(cblas_dtrsm)) cblas_dtrsm;
    decltype(&CONSUMER_SYM(cblas_ctrsm)) cblas_ctrsm;
    decltype(&CONSUMER_SYM(cblas_ztrsm)) cblas_ztrsm;
    decltype(&CONSUMER_SYM(LAPACKE_sgetrf)) LAPACKE_sgetrf;
    decltype(&CONSUMER_SYM(LAPACKE_dgetrf)) LAPACKE_dgetrf;
    decltype(&CONSUMER_SYM(LAPACKE_cgetrf)) LAPACKE_cgetrf;
    decltype(&CONSUMER_SYM(LAPACKE_zgetrf)) LAPACKE_zgetrf;
    decltype(&CONSUMER_SYM(LAPACKE_sgeqrf)) LAPACKE_sgeqrf;
    decltype(&CONSUMER_SYM(LAPACKE_dgeqrf)) LAPACKE_dgeqrf;
    decltype(&CONSUMER_SYM(LAPACKE_cgeqrf)) LAPACKE_cgeqrf;
    decltype(&CONSUMER_SYM(LAPACKE_zgeqrf)) LAPACKE_zgeqrf;
    decltype(&CONSUMER_SYM(LAPACKE_sorgqr)) LAPACKE_sorgqr;
    decltype(&CONSUMER_SYM(LAPACKE_dorgqr)) LAPACKE_dorgqr;
    decltype(&CONSUMER_SYM(LAPACKE_cungqr)) LAPACKE_cungqr;
    decltype(&CONSUMER_SYM(LAPACKE_zungqr)) LAPACKE_zungqr;
    decltype(&CONSUMER_SYM(LAPACKE_spotrf)) LAPACKE_spotrf;
    decltype(&CONSUMER_SYM(LAPACKE_dpotrf)) LAPACKE_dpotrf;
    decltype(&CONSUMER_SYM(LAPACKE_cpotrf)) LAPACKE_cpotrf;
    decltype(&CONSUMER_SYM(LAPACKE_zpotrf)) LAPACKE_zpotrf;
    decltype(&CONSUMER_SYM(LAPACKE_sgesdd)) LAPACKE_sgesdd;
    decltype(&CONSUMER_SYM(LAPACKE_dgesdd)) LAPACKE_dgesdd;
    decltype(&CONSUMER_SYM(LAPACKE_cgesdd)) LAPACKE_cgesdd;
    decltype(&CONSUMER_SYM(LAPACKE_zgesdd)) LAPACKE_zgesdd;
    decltype(&CONSUMER_SYM(LAPACKE_ssyevd)) LAPACKE_ssyevd;
    decltype(&CONSUMER_SYM(LAPACKE_dsyevd)) LAPACKE_dsyevd;
    decltype(&CONSUMER_SYM(LAPACKE_cheevd)) LAPACKE_cheevd;
    decltype(&CONSUMER_SYM(LAPACKE_zheevd)) LAPACKE_zheevd;
    decltype(&CONSUMER_SYM(LAPACKE_sgeev)) LAPACKE_sgeev;
    decltype(&CONSUMER_SYM(LAPACKE_dgeev)) LAPACKE_dgeev;
    decltype(&CONSUMER_SYM(LAPACKE_cgeev)) LAPACKE_cgeev;
    decltype(&CONSUMER_SYM(LAPACKE_zgeev)) LAPACKE_zgeev;
    decltype(&CONSUMER_SYM(LAPACKE_sgees)) LAPACKE_sgees;
    decltype(&CONSUMER_SYM(LAPACKE_dgees)) LAPACKE_dgees;
    decltype(&CONSUMER_SYM(LAPACKE_cgees)) LAPACKE_cgees;
    decltype(&CONSUMER_SYM(LAPACKE_zgees)) LAPACKE_zgees;
    decltype(&CONSUMER_SYM(LAPACKE_sgehrd)) LAPACKE_sgehrd;
    decltype(&CONSUMER_SYM(LAPACKE_dgehrd)) LAPACKE_dgehrd;
    decltype(&CONSUMER_SYM(LAPACKE_cgehrd)) LAPACKE_cgehrd;
    decltype(&CONSUMER_SYM(LAPACKE_zgehrd)) LAPACKE_zgehrd;
    decltype(&CONSUMER_SYM(LAPACKE_ssytrd)) LAPACKE_ssytrd;
    decltype(&CONSUMER_SYM(LAPACKE_dsytrd)) LAPACKE_dsytrd;
    decltype(&CONSUMER_SYM(LAPACKE_chetrd)) LAPACKE_chetrd;
    decltype(&CONSUMER_SYM(LAPACKE_zhetrd)) LAPACKE_zhetrd;
    decltype(&CONSUMER_SYM(LAPACKE_sorghr)) LAPACKE_sorghr;
    decltype(&CONSUMER_SYM(LAPACKE_dorghr)) LAPACKE_dorghr;
    decltype(&CONSUMER_SYM(LAPACKE_cunghr)) LAPACKE_cunghr;
    decltype(&CONSUMER_SYM(LAPACKE_zunghr)) LAPACKE_zunghr;
    decltype(&CONSUMER_SYM(LAPACKE_sorgtr)) LAPACKE_sorgtr;
    decltype(&CONSUMER_SYM(LAPACKE_dorgtr)) LAPACKE_dorgtr;
    decltype(&CONSUMER_SYM(LAPACKE_cungtr)) LAPACKE_cungtr;
    decltype(&CONSUMER_SYM(LAPACKE_zungtr)) LAPACKE_zungtr;
};

/** @brief A table member and the routine's standard name. */
template <auto Member>
struct routine_name {
    static constexpr auto member = Member;
    std::string_view name;
};

inline constexpr std::tuple names{
    routine_name<&table::cblas_strsm>{"cblas_strsm"},       routine_name<&table::cblas_dtrsm>{"cblas_dtrsm"},
    routine_name<&table::cblas_ctrsm>{"cblas_ctrsm"},       routine_name<&table::cblas_ztrsm>{"cblas_ztrsm"},
    routine_name<&table::LAPACKE_sgetrf>{"LAPACKE_sgetrf"}, routine_name<&table::LAPACKE_dgetrf>{"LAPACKE_dgetrf"},
    routine_name<&table::LAPACKE_cgetrf>{"LAPACKE_cgetrf"}, routine_name<&table::LAPACKE_zgetrf>{"LAPACKE_zgetrf"},
    routine_name<&table::LAPACKE_sgeqrf>{"LAPACKE_sgeqrf"}, routine_name<&table::LAPACKE_dgeqrf>{"LAPACKE_dgeqrf"},
    routine_name<&table::LAPACKE_cgeqrf>{"LAPACKE_cgeqrf"}, routine_name<&table::LAPACKE_zgeqrf>{"LAPACKE_zgeqrf"},
    routine_name<&table::LAPACKE_sorgqr>{"LAPACKE_sorgqr"}, routine_name<&table::LAPACKE_dorgqr>{"LAPACKE_dorgqr"},
    routine_name<&table::LAPACKE_cungqr>{"LAPACKE_cungqr"}, routine_name<&table::LAPACKE_zungqr>{"LAPACKE_zungqr"},
    routine_name<&table::LAPACKE_spotrf>{"LAPACKE_spotrf"}, routine_name<&table::LAPACKE_dpotrf>{"LAPACKE_dpotrf"},
    routine_name<&table::LAPACKE_cpotrf>{"LAPACKE_cpotrf"}, routine_name<&table::LAPACKE_zpotrf>{"LAPACKE_zpotrf"},
    routine_name<&table::LAPACKE_sgesdd>{"LAPACKE_sgesdd"}, routine_name<&table::LAPACKE_dgesdd>{"LAPACKE_dgesdd"},
    routine_name<&table::LAPACKE_cgesdd>{"LAPACKE_cgesdd"}, routine_name<&table::LAPACKE_zgesdd>{"LAPACKE_zgesdd"},
    routine_name<&table::LAPACKE_ssyevd>{"LAPACKE_ssyevd"}, routine_name<&table::LAPACKE_dsyevd>{"LAPACKE_dsyevd"},
    routine_name<&table::LAPACKE_cheevd>{"LAPACKE_cheevd"}, routine_name<&table::LAPACKE_zheevd>{"LAPACKE_zheevd"},
    routine_name<&table::LAPACKE_sgeev>{"LAPACKE_sgeev"},   routine_name<&table::LAPACKE_dgeev>{"LAPACKE_dgeev"},
    routine_name<&table::LAPACKE_cgeev>{"LAPACKE_cgeev"},   routine_name<&table::LAPACKE_zgeev>{"LAPACKE_zgeev"},
    routine_name<&table::LAPACKE_sgees>{"LAPACKE_sgees"},   routine_name<&table::LAPACKE_dgees>{"LAPACKE_dgees"},
    routine_name<&table::LAPACKE_cgees>{"LAPACKE_cgees"},   routine_name<&table::LAPACKE_zgees>{"LAPACKE_zgees"},
    routine_name<&table::LAPACKE_sgehrd>{"LAPACKE_sgehrd"}, routine_name<&table::LAPACKE_dgehrd>{"LAPACKE_dgehrd"},
    routine_name<&table::LAPACKE_cgehrd>{"LAPACKE_cgehrd"}, routine_name<&table::LAPACKE_zgehrd>{"LAPACKE_zgehrd"},
    routine_name<&table::LAPACKE_ssytrd>{"LAPACKE_ssytrd"}, routine_name<&table::LAPACKE_dsytrd>{"LAPACKE_dsytrd"},
    routine_name<&table::LAPACKE_chetrd>{"LAPACKE_chetrd"}, routine_name<&table::LAPACKE_zhetrd>{"LAPACKE_zhetrd"},
    routine_name<&table::LAPACKE_sorghr>{"LAPACKE_sorghr"}, routine_name<&table::LAPACKE_dorghr>{"LAPACKE_dorghr"},
    routine_name<&table::LAPACKE_cunghr>{"LAPACKE_cunghr"}, routine_name<&table::LAPACKE_zunghr>{"LAPACKE_zunghr"},
    routine_name<&table::LAPACKE_sorgtr>{"LAPACKE_sorgtr"}, routine_name<&table::LAPACKE_dorgtr>{"LAPACKE_dorgtr"},
    routine_name<&table::LAPACKE_cungtr>{"LAPACKE_cungtr"}, routine_name<&table::LAPACKE_zungtr>{"LAPACKE_zungtr"}};

/** @brief The number of routines in table and names. */
inline constexpr std::size_t kRoutines = 52; // 44 pattern routines and 8 Q-builders
static_assert(std::tuple_size_v<decltype(names)> == kRoutines, "one name per table member");
static_assert(sizeof(table) == kRoutines * sizeof(void (*)()), "one table member per routine");

extern "C" {
/** @brief The table whose entries call through the kernels' own (undefined) symbols. */
const table* consumer_kernels(void);
/**
 * @brief The address the dynamic linker bound to the kernels' reference to <prefix>LAPACKE_dgetrf,
 *        for dladdr.
 */
void* consumer_bound_symbol(void);
}

} // namespace consumer
