// SPDX-License-Identifier: Apache-2.0
/**
 * @file gaussian_process.c
 * @brief A smooth curve with error bars through noisy points, on BLASius.
 *
 * Gaussian process regression: from 400 noisy measurements of a curve we work out the curve at five
 * new points, and how sure we are at each. It takes a Cholesky factorisation (LAPACK), triangular
 * solves and a product (BLAS).
 *
 * With an installed BLASius that pkg-config finds (PKG_CONFIG_PATH=<prefix>/lib/pkgconfig):
 *
 * cc gaussian_process.c $(pkg-config --cflags --libs blasius) -lm \
 *    -Wl,-rpath,$(pkg-config --variable=libdir blasius) -o gaussian_process
 *
 * Then run it twice. The second run uses the OpenBLAS of the system, with no new build:
 *
 * ./gaussian_process
 * BLASIUS_DENSE_PROVIDER=openblas ./gaussian_process
 */
#include <math.h>
#include <stdio.h>

#include <blasius/blasius.h>

enum { POINTS = 400, NEW_POINTS = 5 };

/* The standard CBLAS values: blasius.h takes plain integers. */
enum { COL_MAJOR = 102, NO_TRANS = 111, TRANS = 112, LOWER = 122, NON_UNIT = 131, LEFT = 141 };

/* How alike the curve is at two points: 1 at the same point, almost 0 when they are far apart. */
static double kernel(double a, double b) { return exp(-(a - b) * (a - b) / 2); }

/* Ask BLASius which library serves a routine. */
static void print_provider(const char* routine) {
    char text[8192]; /* holds the strings of `route` */
    blasius_routine_route route;
    const blasius_status status = blasius_get_route(routine, BLASIUS_WIDTH_LP64, &route, text, sizeof text, NULL);
    if (status == BLASIUS_STATUS_OK && route.provider != NULL) {
        printf("%s was served by %s\n", routine, route.provider);
    } else {
        printf("%s: BLASius names no provider (%s)\n", routine, blasius_status_string(status));
    }
}

int main(void) {
    /* The measurements: a sine, and a small fast wave in the place of noise. */
    double x[POINTS];
    double y[POINTS];
    for (int i = 0; i < POINTS; ++i) {
        x[i] = 10.0 * i / (POINTS - 1);
        y[i] = sin(x[i]) + (0.1 * cos(37 * x[i]));
    }

    /* K: how alike the measurements are to each other, with the noise on the diagonal.
     * Matrices are column by column, as LAPACK wants them: k[j] is column j. */
    static double k[POINTS][POINTS];
    for (int j = 0; j < POINTS; ++j) {
        for (int i = 0; i < POINTS; ++i) {
            k[j][i] = kernel(x[i], x[j]) + (i == j ? 0.01 : 0.0);
        }
    }

    /* K = L L^T. L takes the place of K. */
    if (LAPACKE_dpotrf(COL_MAJOR, 'L', POINTS, k[0], POINTS) != 0) {
        (void)fputs("The Cholesky factorisation failed. More noise on the diagonal helps.\n", stderr);
        return 1;
    }

    /* Solve K alpha = y in two steps: L z = y, then L^T alpha = z. Both take the place of y. */
    cblas_dtrsv(COL_MAJOR, LOWER, NO_TRANS, NON_UNIT, POINTS, k[0], POINTS, y, 1);
    cblas_dtrsv(COL_MAJOR, LOWER, TRANS, NON_UNIT, POINTS, k[0], POINTS, y, 1);

    /* v[j]: how alike new point j is to each measurement. */
    const double new_x[NEW_POINTS] = {0.5, 2.5, 5.0, 7.5, 9.5};
    static double v[NEW_POINTS][POINTS];
    for (int j = 0; j < NEW_POINTS; ++j) {
        for (int i = 0; i < POINTS; ++i) {
            v[j][i] = kernel(x[i], new_x[j]);
        }
    }

    /* The curve at the new points, then what the measurements leave uncertain there. */
    double mean[NEW_POINTS];
    cblas_dgemv(COL_MAJOR, TRANS, POINTS, NEW_POINTS, 1.0, v[0], POINTS, y, 1, 0.0, mean, 1);
    cblas_dtrsm(COL_MAJOR, LEFT, LOWER, NO_TRANS, NON_UNIT, POINTS, NEW_POINTS, 1.0, k[0], POINTS, v[0], POINTS);

    puts("     x   sin(x)    curve  error bar");
    for (int j = 0; j < NEW_POINTS; ++j) {
        const double variance = 1 - cblas_ddot(POINTS, v[j], 1, v[j], 1);
        printf("%6.4f  %7.4f  %7.4f     %6.4f\n", new_x[j], sin(new_x[j]), mean[j], 2 * sqrt(variance));
    }
    print_provider("LAPACKE_dpotrf");
    return 0;
}
