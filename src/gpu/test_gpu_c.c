/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_gpu_c.c
 * @brief A C caller of blasius_gpu.h: the header compiles as C, and complex scalars reach the
 *        library by value from C. test_gpu.cpp runs it.
 */
#include <stddef.h>

#include "blasius/blasius_gpu.h"

/** @brief `c = alpha * a * b` for 1x1 matrices on the null stream, called from C. */
/* NOLINTNEXTLINE(misc-use-internal-linkage): test_gpu.cpp calls it */
blasius_status gpu_c_zgemm(double alpha_real, double alpha_imag, const void* a, const void* b, void* c);

blasius_status gpu_c_zgemm(double alpha_real, double alpha_imag, const void* a, const void* b, void* c) {
    const blasius_complex_double alpha = {alpha_real, alpha_imag};
    const blasius_complex_double zero = {0.0, 0.0};
    blasius_gpu_context* ctx = NULL;
    blasius_status status = blasius_gpu_context_create(&ctx, NULL);
    if (status != BLASIUS_STATUS_OK) { return status; }
    status = blasius_gpu_zgemm(ctx, 102, 111, 111, 1, 1, 1, alpha, a, 1, b, 1, zero, c, 1);
    /* The stand-in runs the null stream's work when the handle goes. */
    const blasius_status destroyed = blasius_gpu_context_destroy(ctx);
    return status != BLASIUS_STATUS_OK ? status : destroyed;
}
