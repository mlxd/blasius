/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file first_call.c
 * @brief First call with nothing configured, from an out-of-tree consumer of an installed (or
 *        moved) BLASius: one dgemm per index width.
 *
 * Exits 0 after printing `module <path>` for each loaded module, other than
 * libblasius, whose name mentions a BLAS (Linux and macOS), so tests/package_check.cmake
 * can check that the only ones are the Shipped baseline's two. In a build with
 * no Shipped baseline the first call aborts on purpose; core dumps are
 * switched off first.
 */
/*
 * First call with nothing configured, from an out-of-tree consumer of an
 * installed (or moved) BLASius: one dgemm per index width.
 *
 * Exit 0 after printing, for each loaded module (other than libblasius) whose
 * name mentions a BLAS,
 * `module <path>` (Linux and macOS). tests/package_check.cmake checks that the only BLAS
 * modules are the Shipped baseline's two. With `--expect-abort` the process is
 * about to abort (a build with no Shipped baseline): core dumps are switched
 * off first.
 */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include <stdio.h>
#include <string.h>

#include <blasius/blasius.h>

#include "blasius_test_nocore.h"

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__linux__)
#include <link.h>
#endif

#if defined(__APPLE__) || defined(__linux__)
/* Print `path` when its file name mentions a BLAS and it is not libblasius. */
static void print_if_blas(const char* path) {
    const char* slash = path != NULL ? strrchr(path, '/') : NULL;
    const char* file = slash != NULL ? slash + 1 : path;
    if (file == NULL || strncmp(file, "libblasius.", strlen("libblasius.")) == 0) { return; }
    if (strstr(file, "blas") != NULL || strstr(file, "mkl") != NULL) { printf("module %s\n", path); }
}
#endif

#if defined(__APPLE__)
/* Accelerate's own libBLAS.dylib, which dyld maps into every process, is not matched. */
static void print_modules(void) {
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        print_if_blas(_dyld_get_image_name(i));
    }
}
#elif defined(__linux__)
static int print_module(struct dl_phdr_info* info, size_t size, void* data) {
    (void)size;
    (void)data;
    print_if_blas(info->dlpi_name);
    return 0;
}

static void print_modules(void) { dl_iterate_phdr(print_module, NULL); }
#endif

#define CBLAS_COL_MAJOR 102
#define CBLAS_NO_TRANS  111

int main(int argc, char** argv) {
    blasius_test_no_core_dumps();
    const double a[4] = {1, 3, 2, 4};
    const double b[4] = {5, 7, 6, 8};
    double c[4] = {0, 0, 0, 0};
    (void)argc;
    (void)argv;

    blasius_cblas_dgemm(CBLAS_COL_MAJOR, CBLAS_NO_TRANS, CBLAS_NO_TRANS, 2, 2, 2, 1.0, a, 2, b, 2, 0.0, c, 2);
    if (c[0] != 19 || c[3] != 50) {
        fprintf(stderr, "LP64 dgemm gave %g %g\n", c[0], c[3]);
        return 1;
    }
    for (int i = 0; i < 4; ++i) {
        c[i] = 0;
    }
    blasius_cblas_dgemm_64(CBLAS_COL_MAJOR, CBLAS_NO_TRANS, CBLAS_NO_TRANS, 2, 2, 2, 1.0, a, 2, b, 2, 0.0, c, 2);
    if (c[0] != 19 || c[3] != 50) {
        fprintf(stderr, "ILP64 dgemm gave %g %g\n", c[0], c[3]);
        return 1;
    }
#if defined(__linux__) || defined(__APPLE__)
    print_modules();
#endif
    return 0;
}
