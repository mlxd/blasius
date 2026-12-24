/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file dlopen_shim.c
 * @brief dlopen of the ELF linker-name shim (a linker script, not an object) must fail cleanly:
 *        NULL and an error message, no crash and no second instance of the library.
 *
 * Usage: dlopen_shim <path>.
 */
#include <dlfcn.h>
#include <stdio.h>
int main(int argc, char** argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <shim>\n", argv[0]);
        return 2;
    }
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (h) {
        fprintf(stderr, "dlopen(%s) succeeded; the shim must not be loadable\n", argv[1]);
        dlclose(h);
        return 1;
    }
    const char* err = dlerror();
    if (!err || !*err) {
        fprintf(stderr, "dlopen(%s) failed without an error message\n", argv[1]);
        return 1;
    }
    printf("dlopen failed cleanly: %s\n", err);
    return 0;
}
