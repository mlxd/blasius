/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file real_openblas.c
 * @brief Opt-in real provider: a plain-named static OpenBLAS, linked
 *        whole-archive with BLASius::static_openblas_lp64 and selected with
 *        BLASIUS_DENSE_LP64_PROVIDER=openblas,binding=static_link, serves cblas_ddot and
 *        LAPACKE_dgesv natively.
 */
#define BLASIUS_PREFIXED
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blasius/blasius.h"
#include "blasius/blasius_runtime.h"

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                                 \
        }                                                                            \
    } while (0)

static blasius_route route_of(const char* routine) {
    static char buf[4096];
    blasius_routine_route r;
    CHECK(blasius_get_route(routine, BLASIUS_WIDTH_LP64, &r, buf, sizeof buf, NULL) == BLASIUS_STATUS_OK);
    return r.route;
}

int main(void) {
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    CHECK(blasius_cblas_ddot(3, x, 1, y, 1) == 32.0);

    /* [[2, 1], [1, 3]] z = [3, 5]  ->  z = [0.8, 1.4] */
    double a[4] = {2.0, 1.0, 1.0, 3.0};
    double b[2] = {3.0, 5.0};
    int ipiv[2];
    CHECK(blasius_LAPACKE_dgesv(101 /* LAPACK_ROW_MAJOR */, 2, 1, a, 2, ipiv, b, 1) == 0);
    CHECK(fabs(b[0] - 0.8) < 1e-12 && fabs(b[1] - 1.4) < 1e-12);

    static char buf[4096];
    blasius_slot_info info;
    CHECK(blasius_get_slot_info(BLASIUS_DENSE_LP64, &info, buf, sizeof buf, NULL) == BLASIUS_STATUS_OK);
    printf("lp64: provider '%s', binding %d, initialised %d, primed %d, rebound %d, thread control %d\n", info.provider_name,
           (int)info.binding, info.isolation.initialised, info.isolation.primed, info.isolation.rebound, (int)info.thread_control);
    CHECK(info.binding == BLASIUS_BINDING_STATIC_LINK);
    CHECK(strcmp(info.provider_name, "openblas") == 0);
    CHECK(info.isolation.initialised == 1 && info.isolation.primed == 0 && info.isolation.rebound == 0);
    CHECK(info.thread_control == BLASIUS_THREAD_CONTROL_OPENBLAS);
    CHECK(route_of("cblas_ddot") == BLASIUS_ROUTE_NATIVE);
    CHECK(route_of("LAPACKE_dgesv") == BLASIUS_ROUTE_NATIVE);
    printf("real openblas: ok\n");
    return 0;
}
