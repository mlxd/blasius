/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_gemmtr.c
 * @brief Shipped baseline: ?GEMMTR is ?GEMMT under its other name.
 *
 * Calls ?gemmt_, ?gemmtr_, cblas_?gemmt and cblas_?gemmtr of both widths, in s, d, c and z, and
 * compares each with a product computed here: both triangles, every transpose combination, both
 * CBLAS layouts, and the untouched triangle. OpenBLAS 0.3.34's CMake build compiles ?gemmtr from
 * the wrong source file; openblas_fixes.cmake corrects that.
 */
#include <complex.h>
#include <stdint.h>
#include <stdio.h>

/** @brief The CBLAS enumerator values, spelled here so the test needs no cblas.h. */
enum { ROW_MAJOR = 101, COL_MAJOR = 102, NO_TRANS = 111, TRANS = 112, CONJ_TRANS = 113, UPPER = 121, LOWER = 122 };

/** @brief Largest order and inner size used, and the leading dimension of every matrix. */
enum { MAX_N = 40, LD = MAX_N + 3 };

/** @brief One call's options and sizes. */
typedef struct {
    int layout, uplo, transa, transb, n, k;
} problem;

static int failures = 0;

/** @brief Where element (row, col) of a matrix is stored. */
static int at(int layout, int row, int col) { return layout == COL_MAJOR ? row + (col * LD) : (row * LD) + col; }

/** @brief The character a Fortran caller passes for a CBLAS enumerator. */
static char letter(int option) {
    switch (option) {
        case TRANS: return 'T';
        case CONJ_TRANS: return 'C';
        case UPPER: return 'U';
        case LOWER: return 'L';
        default: return 'N';
    }
}

/** @brief How the CBLAS functions take a scalar: by value (s, d) or by address (c, z). */
#define BY_VALUE(x)   (x)
#define BY_ADDRESS(x) (&(x))

/** @brief Declare one routine's Fortran and CBLAS names, with integers @p I, elements @p T and CBLAS types @p S and @p M. */
#define DECLARE(W, I, NAME, T, S, M)                                                                                      \
    void blasius_##W##_##NAME##_(const char *uplo, const char *transa, const char *transb, const I *n, const I *k,        \
                                 const T *alpha, const T *a, const I *lda, const T *b, const I *ldb, const T *beta, T *c, \
                                 const I *ldc);                                                                           \
    void blasius_##W##_cblas_##NAME(int layout, int uplo, int transa, int transb, I n, I k, S alpha, const M *a, I lda,   \
                                    const M *b, I ldb, S beta, M *c, I ldc);

/** @brief Define check_<W>_<P>: the four names of precision @p P against the product computed here. */
#define DEFINE_CHECK(W, I, P, T, S, M, PASS, TOLERANCE)                                                                            \
    DECLARE(W, I, P##gemmt, T, S, M)                                                                                               \
    DECLARE(W, I, P##gemmtr, T, S, M)                                                                                              \
    static void check_##W##_##P(problem q) {                                                                                       \
        static T a[LD * LD], b[LD * LD], initial[LD * LD], c[LD * LD];                                                             \
        static double complex want[LD * LD];                                                                                       \
        const T alpha = (T)(0.5 - (0.25 * _Complex_I)), beta = (T)(0.75 + (0.5 * _Complex_I));                                     \
        for (int i = 0; i < LD * LD; ++i) {                                                                                        \
            a[i] = (T)((1.0 + (i % 7)) + ((i % 3) * _Complex_I));                                                                  \
            b[i] = (T)((2.0 - (i % 5)) + ((i % 4) * _Complex_I));                                                                  \
            initial[i] = (T)((i % 11) - ((i % 6) * _Complex_I));                                                                   \
            want[i] = initial[i];                                                                                                  \
        }                                                                                                                          \
        for (int row = 0; row < q.n; ++row) {                                                                                      \
            for (int col = 0; col < q.n; ++col) {                                                                                  \
                if (q.uplo == UPPER ? row > col : row < col) continue;                                                             \
                double complex sum = 0.0;                                                                                          \
                for (int l = 0; l < q.k; ++l) {                                                                                    \
                    double complex x = q.transa == NO_TRANS ? a[at(q.layout, row, l)] : a[at(q.layout, l, row)];                   \
                    double complex y = q.transb == NO_TRANS ? b[at(q.layout, l, col)] : b[at(q.layout, col, l)];                   \
                    sum += (q.transa == CONJ_TRANS ? conj(x) : x) * (q.transb == CONJ_TRANS ? conj(y) : y);                        \
                }                                                                                                                  \
                const int e = at(q.layout, row, col);                                                                              \
                want[e] = ((double complex)alpha * sum) + ((double complex)beta * initial[e]);                                     \
            }                                                                                                                      \
        }                                                                                                                          \
        const char uplo = letter(q.uplo), transa = letter(q.transa), transb = letter(q.transb);                                    \
        const I n = q.n, k = q.k, ld = LD;                                                                                         \
        static const char *const names[] = {#P "gemmt_", #P "gemmtr_", "cblas_" #P "gemmt", "cblas_" #P "gemmtr"};                 \
        for (int f = q.layout == COL_MAJOR ? 0 : 2; f < 4; ++f) {                                                                  \
            for (int i = 0; i < LD * LD; ++i) c[i] = initial[i];                                                                   \
            switch (f) {                                                                                                           \
                case 0: blasius_##W##_##P##gemmt_(&uplo, &transa, &transb, &n, &k, &alpha, a, &ld, b, &ld, &beta, c, &ld); break;  \
                case 1: blasius_##W##_##P##gemmtr_(&uplo, &transa, &transb, &n, &k, &alpha, a, &ld, b, &ld, &beta, c, &ld); break; \
                case 2:                                                                                                            \
                    blasius_##W##_cblas_##P##gemmt(q.layout, q.uplo, q.transa, q.transb, n, k, PASS(alpha), a, ld, b, ld,          \
                                                   PASS(beta), c, ld);                                                             \
                    break;                                                                                                         \
                default:                                                                                                           \
                    blasius_##W##_cblas_##P##gemmtr(q.layout, q.uplo, q.transa, q.transb, n, k, PASS(alpha), a, ld, b, ld,         \
                                                    PASS(beta), c, ld);                                                            \
                    break;                                                                                                         \
            }                                                                                                                      \
            for (int i = 0; i < LD * LD; ++i) {                                                                                    \
                if (cabs((double complex)c[i] - want[i]) <= (TOLERANCE) * (1.0 + cabs(want[i]))) continue;                         \
                ++failures;                                                                                                        \
                fprintf(stderr, "%s %s layout=%d %c%c%c n=%d k=%d: element %d is (%g, %g), want (%g, %g)\n", #W, names[f],         \
                        q.layout, uplo, transa, transb, q.n, q.k, i, creal((double complex)c[i]),                                  \
                        cimag((double complex)c[i]), creal(want[i]), cimag(want[i]));                                              \
                break;                                                                                                             \
            }                                                                                                                      \
        }                                                                                                                          \
    }

/** @brief The four precisions of one width. For s and d the casts to T drop every imaginary part. */
#define DEFINE_WIDTH(W, I) \
    DEFINE_REAL(W, I)      \
    DEFINE_COMPLEX(W, I)
#define DEFINE_REAL(W, I)                                      \
    DEFINE_CHECK(W, I, s, float, float, float, BY_VALUE, 1e-4) \
    DEFINE_CHECK(W, I, d, double, double, double, BY_VALUE, 1e-12)
#define DEFINE_COMPLEX(W, I)                                                   \
    DEFINE_CHECK(W, I, c, float complex, const void *, void, BY_ADDRESS, 1e-4) \
    DEFINE_CHECK(W, I, z, double complex, const void *, void, BY_ADDRESS, 1e-12)

DEFINE_WIDTH(lp64, int32_t)
DEFINE_WIDTH(ilp64, int64_t)

/** @brief Every combination of layout, triangle, transposes and size. */
int main(void) {
    static const int transposes[] = {NO_TRANS, TRANS, CONJ_TRANS};
    static const int sizes[][2] = {{1, 1}, {5, 3}, {MAX_N, 20}};
    void (*const checks[])(problem) = {check_lp64_s,  check_lp64_d,  check_lp64_c,  check_lp64_z,
                                       check_ilp64_s, check_ilp64_d, check_ilp64_c, check_ilp64_z};
    for (int layout = ROW_MAJOR; layout <= COL_MAJOR; ++layout)
        for (int uplo = UPPER; uplo <= LOWER; ++uplo)
            for (int ta = 0; ta < 3; ++ta)
                for (int tb = 0; tb < 3; ++tb)
                    for (int s = 0; s < 3; ++s)
                        for (int f = 0; f < 8; ++f)
                            checks[f]((problem){layout, uplo, transposes[ta], transposes[tb], sizes[s][0], sizes[s][1]});
    if (failures) {
        fprintf(stderr, "%d wrong results\n", failures);
        return 1;
    }
    printf("lp64 + ilp64: ?gemmt and ?gemmtr are right in s, d, c and z, by both their names\n");
    return 0;
}
