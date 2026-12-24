/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file runner.c
 * @brief Uses a pin library built by blasius_add_adapter_pin_library() from an installed BLASius.
 *
 * `pin_runner <shared|static> <fixture.so> <work dir> [<pin library>]`
 *
 * It makes K+1 providers that differ only by library path (K is the build's compiled-in pin slots),
 * so that the compiled-in slots are all taken and the last provider needs a slot the pin library
 * adds. Each one is made the Active provider, and a lookup of LAPACKE_dgesv must serve a working
 * pinned entry.
 *
 * - shared: the pin library is named in `adapter_pin_libs`. It is not mapped before the last lookup
 *   and is mapped after it.
 * - static: the pin archive is linked into this program, and a static libblasius.a walks its linker
 *   section. The program is linked with `--wrap=dlopen`, so that every `dlopen` is recorded, and the
 *   last lookup, which takes the archive's slot, makes none. ELF only, as static pins are.
 *
 * Prints `pin_runner <mode>: ok` and exits 0 when every check holds.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <stdint.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blasius/blasius.h"
#include "blasius/blasius_config.h"

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                                 \
        }                                                                            \
    } while (0)

/* ---- dlopen counter (the program is linked with -Wl,--wrap=dlopen) ---------------------- */

#define MAX_CALLS 256
static char g_paths[MAX_CALLS][512];
static int g_calls = 0; /* stays 0 on macOS, whose linker has no --wrap */

#ifndef __APPLE__
void* __real_dlopen(const char* path, int flags);
void* __wrap_dlopen(const char* path, int flags) {
    if (g_calls < MAX_CALLS) { snprintf(g_paths[g_calls], sizeof g_paths[0], "%s", path != NULL ? path : "(null)"); }
    ++g_calls;
    return __real_dlopen(path, flags);
}
#endif

/* ---- the checks ------------------------------------------------------------------------- */

typedef int dgesv_fn(int, int, int, double*, int, int*, double*, int);

/* b[0] of a 2x2 solve through `fn`: 10 * the fixture's tag when the pinned entry reached its dgesv. */
static double dgesv_through(void (*fn)(void)) {
    double a[4] = {1.0, 0.0, 0.0, 1.0};
    double b[2] = {1.0, 1.0};
    int ipiv[2] = {0, 0};
    const int info = ((dgesv_fn*)fn)(102 /* LAPACK_COL_MAJOR */, 2, 1, a, 2, ipiv, b, 2);
    return info == 0 ? b[0] : -1.0;
}

static int copy_file(const char* from, const char* to) {
    FILE* in = fopen(from, "rb");
    FILE* out = fopen(to, "wb");
    if (in == NULL || out == NULL) { return -1; }
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { return -1; }
    }
    fclose(in);
    return fclose(out);
}

/* Whether this process has `path` mapped, from /proc/self/maps (Linux) or dyld's image list (macOS). */
static int is_mapped(const char* path) {
#ifdef __APPLE__
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const char* name = _dyld_get_image_name(i);
        if (name != NULL && strstr(name, path) != NULL) { return 1; }
    }
    return 0;
#else
    FILE* maps = fopen("/proc/self/maps", "r");
    CHECK(maps != NULL);
    char line[4096];
    int found = 0;
    while (fgets(line, sizeof line, maps) != NULL) {
        if (strstr(line, path) != NULL) { found = 1; }
    }
    fclose(maps);
    return found;
#endif
}

static int slots_used(void) {
    blasius_build_info b;
    CHECK(blasius_get_build_info(&b) == BLASIUS_STATUS_OK);
    return b.adapter_pin_slots_used[BLASIUS_WIDTH_LP64];
}

int main(int argc, char** argv) {
    CHECK(argc >= 4);
    const int is_static = strcmp(argv[1], "static") == 0;
    CHECK(is_static || argc == 5);
    const char* fixture = argv[2];
    const char* work = argv[3];
    const char* pin = is_static ? NULL : argv[4];

    blasius_build_info b;
    CHECK(blasius_get_build_info(&b) == BLASIUS_STATUS_OK);
    CHECK(b.lapacke_adapter != 0);
    const int k = b.adapter_pin_slots;
    CHECK(b.adapter_pin_cap == 64);

    if (!is_static) {
        const char* libs[] = {pin};
        CHECK(blasius_set_adapter_pin_libs(libs, 1) == BLASIUS_STATUS_OK);
    }

    for (int i = 0; i <= k; ++i) {
        char path[1024];
        snprintf(path, sizeof path, "%s/fixture_%d.so", work, i);
        CHECK(copy_file(fixture, path) == 0);
        blasius_provider_spec spec = {0};
        spec.path = path;
        spec.prefix = "fxf_";
        spec.suffix = "";
        /* Prepare the provider first (the Swap opens it), so that the lookup below measures the pin alone. */
        CHECK(blasius_set_provider(BLASIUS_DENSE_LP64, &spec) == BLASIUS_STATUS_OK);
        /* A raw lookup resolves the Slot, which opens the provider; this fixture has no LAPACKE symbol, so it is not found. */
        void (*raw)(void) = NULL;
        (void)blasius_lookup_raw("LAPACKE_dgesv", BLASIUS_WIDTH_LP64, &raw);
        const int before = g_calls;
        void (*fn)(void) = NULL;
        CHECK(blasius_lookup("LAPACKE_dgesv", BLASIUS_WIDTH_LP64, &fn) == BLASIUS_STATUS_OK);
        CHECK(fn != NULL);
        CHECK(dgesv_through(fn) == 10.0);
        CHECK(slots_used() == i + 1);
        if (i < k) {
            CHECK(g_calls == before);
            CHECK(!is_mapped("pins")); /* a compiled-in slot served it: nothing was added */
        } else if (is_static) {
            CHECK(g_calls == before); /* the archive registered with no dlopen at all */
        } else {
            CHECK(is_mapped(pin)); /* the library the field names, opened for this lookup */
        }
    }

    /* The static form opens nothing but the providers: the main program (NULL) and the fixture copies. */
    for (int i = 0; is_static && i < g_calls && i < MAX_CALLS; ++i) {
        CHECK(strcmp(g_paths[i], "(null)") == 0 || strstr(g_paths[i], "fixture_") != NULL);
    }
    printf("pin_runner %s: ok (K=%d, dlopen calls %d)\n", argv[1], k, g_calls);
    return 0;
}
