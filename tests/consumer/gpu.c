/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file gpu.c
 * @brief A C program linked with the installed libblasius_gpu alone. It needs no GPU: with no
 *        provider chosen, a context can't be created.
 */
#include <stddef.h>

#include <blasius/blasius_gpu.h>

int main(void) {
    blasius_gpu_context* ctx = NULL;
    return blasius_gpu_context_create(&ctx, NULL) == BLASIUS_STATUS_NO_PROVIDER && ctx == NULL ? 0 : 1;
}
