/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file app.c
 * @brief Static link through registration objects (ADR 0003), from C against the
 *        real libblasius.
 *
 * One case per process (`app <case> ...`): a Slot resolves once. The test sets
 * the configuration through the environment, so selection is checked from a
 * configuration source, not from code.
 *
 * Programs built from this file:
 *   static_reg_app           the fake static OpenBLAS (tag 1) linked
 *                            whole-archive with BLASius::static_openblas_lp64
 *                            (APP_HOOKS: it may call the fake's test hooks)
 *   static_reg_nowhole_<ld>  the same archive linked without whole-archive,
 *                            by GNU ld (bfd) or lld
 *   static_reg_mkl_app       the fake (tag 6) linked whole-archive with
 *                            BLASius::static_mkl_lp64 (x86_64 Linux only)
 *
 * Fixtures: cblas_ddot of three ones gives 1000 * tag + 3 (fake_openblas.c:
 * tag 1 linked here, tag 2 runtime-loadable as libopenblas.so, tag 3 in the
 * shared Consumer libstatic_cons.so); the Baseline provider (fake_baseline.c)
 * gives 9003, and serves cblas_dasum, which no fake OpenBLAS has.
 */
#define _GNU_SOURCE

#define BLASIUS_PREFIXED
#include <dlfcn.h>

#include "blasius/blasius.h"
#include "blasius/blasius_runtime.h"
#if !defined(__APPLE__)
#include <link.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                                 \
        }                                                                            \
    } while (0)

#ifdef APP_HOOKS
int fx_init_calls(void);
int fx_threads(void);
int fx_ddot_calls(void);
#endif

static const double kOnes[3] = {1.0, 1.0, 1.0};
static char g_buf[1 << 20];

static double ddot3(void) { return blasius_cblas_ddot(3, kOnes, 1, kOnes, 1); }

static blasius_slot_info lp64_info(void) {
    blasius_slot_info info;
    CHECK(blasius_get_slot_info(BLASIUS_DENSE_LP64, &info, g_buf, sizeof g_buf, NULL) == BLASIUS_STATUS_OK);
    CHECK(info.active);
    printf("lp64: provider '%s' from '%s', binding %d, primed %d, rebound %d, initialised %d, thread control %d\n", info.provider_name,
           info.library_path != NULL ? info.library_path : "(none)", (int)info.binding, info.isolation.primed, info.isolation.rebound,
           info.isolation.initialised, (int)info.thread_control);
    return info;
}

static blasius_route route_of(const char* routine) {
    static char buf[4096];
    blasius_routine_route r;
    CHECK(blasius_get_route(routine, BLASIUS_WIDTH_LP64, &r, buf, sizeof buf, NULL) == BLASIUS_STATUS_OK);
    printf("route of %s: %d via '%s'\n", routine, (int)r.route, r.provider != NULL ? r.provider : "(none)");
    return r.route;
}

static const char* base_name(const char* path) {
    const char* slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

#if !defined(__APPLE__)
struct find_object {
    const char* name;
    int found;
};

static int find_cb(struct dl_phdr_info* info, size_t size, void* data) {
    (void)size;
    struct find_object* f = (struct find_object*)data;
    if (info->dlpi_name != NULL && strcmp(base_name(info->dlpi_name), f->name) == 0) { f->found = 1; }
    return 0;
}

/* Whether an object with this file name is mapped (dl_iterate_phdr). */
static int mapped(const char* path) {
    struct find_object f = {base_name(path), 0};
    dl_iterate_phdr(find_cb, &f);
    return f.found;
}
#else
/* Whether `path` is loaded: a no-load open finds it (macOS has no
 * dl_iterate_phdr). */
static int mapped(const char* path) {
    void* h = dlopen(path, RTLD_NOW | RTLD_NOLOAD);
    if (h == NULL) { return 0; }
    dlclose(h);
    return 1;
}
#endif

int main(int argc, char** argv) {
    CHECK(argc >= 2);
    const char* mode = argv[1];
    setvbuf(stdout, NULL, _IONBF, 0);

#ifdef APP_HOOKS
    if (strcmp(mode, "select") == 0) {
        /* provider = openblas picks the registered copy: calls dispatch to
         * it, it reports static link, init ran (through the table), prime
         * and rebind did not, and thread control came through the table. */
        CHECK(ddot3() == 1003.0);
        const blasius_slot_info info = lp64_info();
        CHECK(info.binding == BLASIUS_BINDING_STATIC_LINK);
        CHECK(strcmp(info.provider_name, "openblas") == 0);
        CHECK(info.library_path != NULL && strstr(info.library_path, "static_reg_app") != NULL);
        CHECK(info.isolation.initialised == 1);
        CHECK(info.isolation.primed == 0);
        CHECK(info.isolation.rebound == 0);
        CHECK(fx_init_calls() == 1);
        CHECK(info.thread_control == BLASIUS_THREAD_CONTROL_OPENBLAS);
        CHECK(blasius_set_num_threads(3) == BLASIUS_STATUS_OK);
        CHECK(fx_threads() == 3);
        CHECK(route_of("cblas_ddot") == BLASIUS_ROUTE_NATIVE);
        printf("select: ok\n");
        return 0;
    }
    if (strcmp(mode, "prime") == 0) {
        /* static_reg_mkl_app: the fake registered as mkl, whose preset primes
         * with one length-1 cblas_ddot before rebinding. Neither runs for a
         * registered provider: the only cblas_ddot call is this one. */
        CHECK(ddot3() == 6003.0);
        const blasius_slot_info info = lp64_info();
        CHECK(info.binding == BLASIUS_BINDING_STATIC_LINK);
        CHECK(strcmp(info.provider_name, "mkl") == 0);
        CHECK(info.isolation.primed == 0 && info.isolation.rebound == 0);
        CHECK(fx_ddot_calls() == 1);
        printf("prime: ok\n");
        return 0;
    }
    if (strcmp(mode, "gap") == 0) {
        /* cblas_dasum is not in the archive: a Gap to the Baseline provider. */
        CHECK(ddot3() == 1003.0);
        CHECK(blasius_cblas_dasum(3, kOnes, 1) == 9003.0);
        CHECK(route_of("cblas_dasum") == BLASIUS_ROUTE_GAP_BASELINE);
        CHECK(route_of("cblas_ddot") == BLASIUS_ROUTE_NATIVE);
        printf("gap: ok\n");
        return 0;
    }
    if (strcmp(mode, "shadow") == 0) {
        /* `shadow <tag> <binding>`: which copy serves, and how it was bound. */
        CHECK(argc == 4);
        const int tag = atoi(argv[2]);
        const double got = ddot3();
        printf("shadow: ddot %.1f\n", got);
        CHECK(got == tag * 1000.0 + 3.0);
        const blasius_slot_info info = lp64_info();
        const blasius_binding want = strcmp(argv[3], "static_link") == 0 ? BLASIUS_BINDING_STATIC_LINK : BLASIUS_BINDING_RUNTIME_LOAD;
        CHECK(info.binding == want);
        printf("shadow: ok\n");
        return 0;
    }
#endif

    if (strcmp(mode, "dup") == 0) {
        /* `dup <libstatic_cons.so>`: a second registration of openblas lp64
         * becomes openblas@libstatic_cons.so, selectable by that name. */
        CHECK(argc == 3);
        void* cons = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
        CHECK(cons != NULL);
        CHECK(ddot3() == 3003.0);
        const blasius_slot_info info = lp64_info();
        CHECK(info.binding == BLASIUS_BINDING_STATIC_LINK);
        CHECK(strncmp(info.provider_name, "openblas@libstatic_cons.", 24) == 0);
        CHECK(strncmp(base_name(info.library_path), "libstatic_cons.", 15) == 0);
        /* The first registration keeps the plain name. */
        blasius_provider_spec first = {0};
        first.name = "openblas";
        void (*fn)(void) = NULL;
        CHECK(blasius_lookup_named(&first, BLASIUS_WIDTH_LP64, "cblas_ddot", &fn) == BLASIUS_STATUS_OK);
        CHECK(((double (*)(int, const double*, int, const double*, int))fn)(3, kOnes, 1, kOnes, 1) == 1003.0);
        printf("dup: ok\n");
        return 0;
    }
    if (strcmp(mode, "pin") == 0) {
        /* `pin <libstatic_cons.so> <unpinned module>`: registration pins the
         * shared Consumer, so dlclose leaves it mapped; an ordinary module is
         * unmapped, which shows the check can see the difference. */
        CHECK(argc == 4);
        void* cons = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
        CHECK(cons != NULL);
        CHECK(mapped(argv[2]));
        CHECK(dlclose(cons) == 0);
        CHECK(mapped(argv[2]));
        void* plain = dlopen(argv[3], RTLD_NOW | RTLD_LOCAL);
        CHECK(plain != NULL);
        CHECK(mapped(argv[3]));
        CHECK(dlclose(plain) == 0);
        CHECK(!mapped(argv[3]));
        printf("pin: ok\n");
        return 0;
    }
    if (strcmp(mode, "nowhole") == 0) {
        /* The archive linked without whole-archive: the registration links,
         * every entry is null, and every routine is a Gap to the Baseline
         * provider. */
        CHECK(ddot3() == 9003.0);
        const blasius_slot_info info = lp64_info();
        CHECK(info.binding == BLASIUS_BINDING_STATIC_LINK);
        CHECK(strcmp(info.provider_name, "openblas") == 0);
        blasius_coverage cov;
        CHECK(blasius_get_coverage(BLASIUS_DENSE_LP64, &cov, g_buf, sizeof g_buf, NULL) == BLASIUS_STATUS_OK);
        printf("nowhole: %zu routines, %zu native, %zu adapter, %zu gaps\n", cov.routine_count, cov.native_count, cov.adapter_count,
               cov.n_gaps);
        CHECK(cov.native_count == 0 && cov.adapter_count == 0 && cov.n_gaps == cov.routine_count);
        CHECK(route_of("cblas_ddot") == BLASIUS_ROUTE_GAP_BASELINE);
        printf("nowhole: ok\n");
        return 0;
    }
    fprintf(stderr, "unknown case '%s'\n", mode);
    return 2;
}
