/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file torch_counting.c
 * @brief A provider that counts the calls of each routine and passes them on to a real one.
 *
 * It has the routines of python/addons/torch/names.txt, as cnt_dgemm_ and so on. torch_package.py
 * writes them to names.inc, one COUNTED(<name>) per line, and compiles this file, with
 *
 *   COUNTED_LIBRARY  the library that does the work
 *   COUNTED_PREFIX   what its names begin with
 *
 * An entry is an assembler jump, so it needs no signature. Linux on x86_64 only.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

#define COUNTED(name) #name,
static const char* const kNames[] = {
#include "names.inc"
};
#undef COUNTED

enum { kCount = sizeof kNames / sizeof kNames[0] };

/* Seen by the assembler below, so neither static nor exported. */
__attribute__((visibility("hidden"))) void* counted_targets[kCount];
__attribute__((visibility("hidden"))) unsigned long counted_calls[kCount];

int counted_size(void) { return kCount; }
const char* counted_name(int i) { return kNames[i]; }
unsigned long counted_get(int i) { return __atomic_load_n(&counted_calls[i], __ATOMIC_RELAXED); }
void counted_reset(void) {
    for (int i = 0; i < kCount; ++i) {
        __atomic_store_n(&counted_calls[i], 0, __ATOMIC_RELAXED);
    }
}

__attribute__((constructor)) static void find_targets(void) {
    void* library = dlopen(COUNTED_LIBRARY, RTLD_NOW | RTLD_LOCAL);
    for (int i = 0; i < kCount; ++i) {
        char name[128];
        (void)snprintf(name, sizeof name, "%s%s", COUNTED_PREFIX, kNames[i]);
        counted_targets[i] = library != NULL ? dlsym(library, name) : NULL;
        if (counted_targets[i] == NULL) {
            (void)fprintf(stderr, "torch_counting: no %s in %s\n", name, COUNTED_LIBRARY);
            abort();
        }
    }
}

__asm__(".set counted_index, 0\n"
        ".macro counted name\n"
        ".globl cnt_\\name\n"
        ".type cnt_\\name, @function\n"
        ".p2align 4\n"
        "cnt_\\name:\n"
        "endbr64\n"
        "lock incq counted_calls + 8 * counted_index(%rip)\n"
        "jmp *counted_targets + 8 * counted_index(%rip)\n"
        ".size cnt_\\name, . - cnt_\\name\n"
        ".set counted_index, counted_index + 1\n"
        ".endm\n"
        ".pushsection .text");
#define COUNTED(name) __asm__("counted " #name);
#include "names.inc"
__asm__(".popsection");
