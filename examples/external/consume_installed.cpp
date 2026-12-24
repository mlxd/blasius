// SPDX-License-Identifier: Apache-2.0
/**
 * @file consume_installed.cpp
 * @brief Example 5 — consuming an *installed* BLASius.
 *
 * Nothing here knows about the BLASius source tree. The package was installed
 * with `cmake --install`, found with `find_package(BLASius)`, and linked as
 * `BLASius::blasius`. What that gets you:
 *
 *   <blasius/blasius.h>         the dispatched CBLAS/LAPACKE surface
 *   <blasius/blasius_sparse.h>  the CSR sparse surface
 *
 * libblasius exports only its C API, so that is all an installed consumer can
 * call. The header-only C++ wrapper (<blasius/blasius.hpp>) is built on the
 * same C functions; example 2 (internal/programmatic_provider.cpp) uses it.
 */
#include <cmath>
#include <cstdio>

#include <blasius/blasius.h>
#include <blasius/blasius_sparse.h>

namespace {

constexpr int kRowMajor = 101;
constexpr int kNoTrans = 111;

int check(const char* what, double got, double want) {
    const bool ok = std::fabs(got - want) < 1e-9;
    std::printf("  %-24s %9.4f (expected %8.4f) %s\n", what, got, want, ok ? "ok" : "MISMATCH");
    return ok ? 0 : 1;
}

} // namespace

int main() {
    int failures = 0;

    // 1. Dense, via the ordinary public surface. Provider comes from
    //    BLASIUS_BLAS_LIB or the default search — no code change either way.
    std::puts("dense (LP64)");
    const double a[6] = {1, 2, 3, 4, 5, 6};
    const double b[6] = {7, 8, 9, 10, 11, 12};
    double c[4] = {0};
    cblas_dgemm(kRowMajor, kNoTrans, kNoTrans, 2, 2, 3, 1.0, a, 3, b, 2, 0.0, c, 2);
    failures += check("cblas_dgemm C[0][0]", c[0], 58.0);
    failures += check("cblas_dgemm C[1][1]", c[3], 154.0);

    // 2. Library identity and the unified thread-control endpoints.
    std::puts("\nlibrary");
    std::printf("  blasius_version          %s\n", blasius_version());
    std::printf("  thread count             %d\n", blasius_get_num_threads());
    blasius_set_num_threads(1);
    std::printf("  after set_num_threads(1) %d\n", blasius_get_num_threads());

    // 3. Sparse, from the same installed package.
    std::puts("\nsparse");
    std::printf("  provider                 %s\n", blasius_sparse_provider_name(BLASIUS_WIDTH_LP64));
    const int row_ptr[] = {0, 2, 3, 5};
    const int col_ind[] = {0, 2, 1, 0, 2};
    const double values[] = {1, 2, 3, 4, 5};
    const double x[3] = {1, 2, 3};
    double y[3] = {0};

    blasius_sparse_mat* mat = nullptr;
    if (blasius_sparse_create_csr_d(&mat, 3, 3, 5, row_ptr, col_ind, values) == BLASIUS_SPARSE_OK) {
        blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, mat, x, 0.0, y);
        failures += check("spmv y[2]", y[2], 19.0);
        blasius_sparse_destroy(mat);
    } else {
        std::puts("  matrix creation failed");
        ++failures;
    }

    std::printf("\n%s\n", failures ? "FAILED" : "all checks passed");
    return failures != 0;
}
