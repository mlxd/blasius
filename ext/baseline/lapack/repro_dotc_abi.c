/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file repro_dotc_abi.c
 * @brief Reproducer for the complex-return ABI mismatch in a C_LAPACK Shipped baseline.
 *
 * Not part of the gate.
 *
 * OpenBLAS's f2c-translated TMGLIB generators claghe/clagsy/zlaghe/zlagsy call
 * cdotc_/zdotc_ with a hidden result pointer (f2c style) while the baseline's
 * BLAS cdotc_/zdotc_ returns the complex by value, so the first call crashes in
 * cdotc_k_*. The computational LAPACK routines (cpotf2 and friends) carry a local
 * static inline copy of the dot product, so they never make that call.
 *
 *   cc repro_dotc_abi.c -DP=blasius_lp64_ -DINT=int \
 *      -L<baseline>/lib/blasius -l:libblasius_openblas_lp64.so \
 *      -Wl,-rpath,<baseline>/lib/blasius -o repro && ./repro potrf && ./repro claghe
 *
 * (ILP64: -DP=blasius_ilp64_ -DINT=long, link libblasius_openblas_ilp64.so.)
 * Exit status: potrf 0 when correct; claghe is expected to die with SIGSEGV on a
 * C_LAPACK baseline, and to print "ok" on a Fortran one.
 */
#include <complex.h>
#include <stdio.h>
#include <string.h>

/** @brief Paste the baseline's prefix @p P onto a LAPACKE name (CAT_ is the helper). */
#define CAT_(a, b) a##b
#define CAT(a, b) CAT_(a, b)
#define LAPACKE_CPOTRF CAT(P, LAPACKE_cpotrf)
#define LAPACKE_CLAGHE CAT(P, LAPACKE_claghe)
/** @brief LAPACK_COL_MAJOR, spelled here so the reproducer needs no LAPACKE header. */
#define LAPACK_COL_MAJOR 102

/** @brief The baseline's prefixed LAPACKE_cpotrf: never reaches cdotc_ (control case). */
extern INT LAPACKE_CPOTRF(int layout, char uplo, INT n, float _Complex *a, INT lda);
/** @brief The baseline's prefixed LAPACKE_claghe: reaches cdotc_ through f2c TMGLIB (the crash). */
extern INT LAPACKE_CLAGHE(int layout, INT n, INT k, const float *d, float _Complex *a,
                          INT lda, INT *iseed);

/** @brief Run `potrf` (must succeed) or `claghe` (crashes on a C_LAPACK baseline), as argv[1] says. */
int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "potrf")) {
        /* A = [[4, 1+i], [1-i, 3]] Hermitian positive definite, lower triangle
         * stored; L11 = 2, L21 = (1-i)/2. */
        float _Complex a[4] = {4.0f, 1.0f - 1.0f * I, 0.0f, 3.0f};
        INT info = LAPACKE_CPOTRF(LAPACK_COL_MAJOR, 'L', 2, a, 2);
        float l11 = crealf(a[0]);
        float l21r = crealf(a[1]), l21i = cimagf(a[1]);
        printf("cpotrf info=%ld L11=%g L21=(%g,%g)\n", (long)info, l11, l21r, l21i);
        return !(info == 0 && l11 > 1.99f && l11 < 2.01f && l21r > 0.49f && l21r < 0.51f
                 && l21i < -0.49f && l21i > -0.51f);
    }
    if (argc == 2 && !strcmp(argv[1], "claghe")) {
        float d[3] = {1.0f, 2.0f, 3.0f};
        float _Complex a[9];
        INT iseed[4] = {1, 2, 3, 5};
        INT info = LAPACKE_CLAGHE(LAPACK_COL_MAJOR, 3, 0, d, a, 3, iseed);
        printf("claghe info=%ld ok\n", (long)info);
        return info != 0;
    }
    fprintf(stderr, "usage: %s potrf|claghe\n", argv[0]);
    return 2;
}
