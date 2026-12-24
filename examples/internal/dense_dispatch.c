// SPDX-License-Identifier: Apache-2.0
/**
 * @file dense_dispatch.c
 * @brief Example 1 — the zero-configuration path.
 *
 * Include <blasius/blasius.h> and call plain CBLAS/LAPACKE. No init call, no
 * provider names in the source: the first call on each index width lazily
 * resolves a provider (environment configuration first, then the registry's
 * default candidate list). Which provider that turns out to be is a run-time
 * decision made by whoever launches the binary — see run_examples.sh.
 *
 * Both widths are exercised: canonical names use 32-bit indices, _64-suffixed
 * names use 64-bit indices, and the two are independent slots, so a single
 * process can sit on scipy's LP64 OpenBLAS and numpy's ILP64 OpenBLAS at once.
 */
/* The ILP64 section below spells its indices `long long`; blasius.h's default
 * 64-bit index type is int64_t (`long` on Linux), which gcc 16 rejects as an
 * incompatible pointer type for the ipiv array. */
#define BLASIUS_INT64 long long
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <blasius/blasius.h>

/* CBLAS enumerators are plain ints at the ABI level (blasius.h deliberately
 * does not redeclare the enums, so a provider's own cblas.h can coexist in
 * other translation units). These are the standard values. */
#define ROW_MAJOR 101
#define NO_TRANS  111

static int check(const char* what, double got, double want) {
    const int ok = fabs(got - want) < 1e-9;
    printf("  %-28s %10.4f (expected %8.4f) %s\n", what, got, want, ok ? "ok" : "MISMATCH");
    return ok;
}

/* LP64: canonical symbol names, 32-bit indices. */
static int run_lp64(void) {
    int failures = 0;

    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    failures += !check("cblas_ddot", cblas_ddot(3, x, 1, y, 1), 32.0);

    /* C(2x2) = A(2x3) * B(3x2), row-major. */
    const double a[6] = {1, 2, 3, 4, 5, 6};
    const double b[6] = {7, 8, 9, 10, 11, 12};
    double c[4] = {0};
    cblas_dgemm(ROW_MAJOR, NO_TRANS, NO_TRANS, 2, 2, 3, 1.0, a, 3, b, 2, 0.0, c, 2);
    failures += !check("cblas_dgemm C[0][0]", c[0], 58.0);
    failures += !check("cblas_dgemm C[1][1]", c[3], 154.0);

    /* Solve A x = rhs for the 3x3 system with solution (2, 3, -1). Both
     * arrays are overwritten in place, hence the local copies. */
    double lu[9] = {2, 1, -1, -3, -1, 2, -2, 1, 2};
    double rhs[3] = {8, -11, -3};
    int ipiv[3] = {0};
    const int info = LAPACKE_dgesv(ROW_MAJOR, 3, 1, lu, 3, ipiv, rhs, 1);
    printf("  %-28s info=%d\n", "LAPACKE_dgesv", info);
    failures += (info != 0);
    failures += !check("  x[0]", rhs[0], 2.0);
    failures += !check("  x[1]", rhs[1], 3.0);
    failures += !check("  x[2]", rhs[2], -1.0);

    return failures;
}

/* ILP64: _64-suffixed names, 64-bit indices. Fed by a separate provider slot. */
static int run_ilp64(void) {
    int failures = 0;

    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    failures += !check("cblas_ddot_64", cblas_ddot_64(3LL, x, 1LL, y, 1LL), 32.0);

    const double a[6] = {1, 2, 3, 4, 5, 6};
    const double b[6] = {7, 8, 9, 10, 11, 12};
    double c[4] = {0};
    cblas_dgemm_64(ROW_MAJOR, NO_TRANS, NO_TRANS, 2LL, 2LL, 3LL, 1.0, a, 3LL, b, 2LL, 0.0, c, 2LL);
    failures += !check("cblas_dgemm_64 C[0][0]", c[0], 58.0);
    failures += !check("cblas_dgemm_64 C[1][1]", c[3], 154.0);

    double lu[9] = {2, 1, -1, -3, -1, 2, -2, 1, 2};
    double rhs[3] = {8, -11, -3};
    long long ipiv[3] = {0};
    const long long info = LAPACKE_dgesv_64(ROW_MAJOR, 3LL, 1LL, lu, 3LL, ipiv, rhs, 1LL);
    printf("  %-28s info=%lld\n", "LAPACKE_dgesv_64", info);
    failures += (info != 0);
    failures += !check("  x[0]", rhs[0], 2.0);
    failures += !check("  x[2]", rhs[2], -1.0);

    return failures;
}

/* Usage: example_dense_dispatch [--lp64|--ilp64] [--threads=N]
 *
 * The width flags exist because the two slots resolve independently: a machine
 * may have a usable LP64 provider and no usable ILP64 one, and a dispatched
 * call that cannot be satisfied aborts by design (CBLAS has no error channel).
 * Restricting the run makes it possible to exercise one slot at a time. */
int main(int argc, char** argv) {
    int want_lp64 = 1;
    int want_ilp64 = 1;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--lp64") == 0) {
            want_ilp64 = 0;
        } else if (strcmp(argv[i], "--ilp64") == 0) {
            want_lp64 = 0;
        } else if (strncmp(argv[i], "--threads=", 10) == 0) {
            /* One endpoint for every provider family (OpenBLAS, MKL, OpenMP).
             * Calling it before the first BLAS call is fine: the count is
             * recorded and applied when a provider loads. */
            blasius_set_num_threads(atoi(argv[i] + 10));
        } else {
            fprintf(stderr, "usage: %s [--lp64|--ilp64] [--threads=N]\n", argv[0]);
            return 2;
        }
    }

    int failures = 0;
    if (want_lp64) {
        puts("LP64 surface (cblas_*, LAPACKE_*)");
        failures += run_lp64();
    }
    if (want_ilp64) {
        puts(want_lp64 ? "\nILP64 surface (cblas_*_64, LAPACKE_*_64)" : "ILP64 surface (cblas_*_64, LAPACKE_*_64)");
        failures += run_ilp64();
    }

    printf("\nblasius_get_num_threads() = %d\n", blasius_get_num_threads());
    printf("%s\n", failures ? "FAILED" : "all checks passed");
    return failures != 0;
}
