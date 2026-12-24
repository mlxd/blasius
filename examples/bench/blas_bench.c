// SPDX-License-Identifier: Apache-2.0
/**
 * @file blas_bench.c
 * @brief Provider and binding-mode benchmark.
 *
 * One kernel source, compiled three ways, so the only difference between the
 * binaries is *how the BLAS call is bound*:
 *
 *   BENCH_STATIC     the provider is on the link line; calls bind at link time
 *                    and go straight through the PLT. No BLASius at all — this
 *                    is the baseline any dispatch layer has to be measured
 *                    against.
 *   BENCH_DYNAMIC    the program dlopen()s a provider and dlsym()s each entry
 *                    point itself, then calls through a function pointer. This
 *                    is the hand-rolled version of what BLASius does, and shows
 *                    what you have to write (and re-write per provider) to get
 *                    run-time selection without it.
 *   BENCH_DISPATCH   the ordinary BLASius surface: stub -> Active provider table
 *                    -> cached symbol -> indirect call.
 *
 * Two kernels, chosen because they sit at opposite ends of the work-per-call
 * scale:
 *
 *   dgemm   O(n^3) work per call. Reports GFLOP/s. At any useful size this
 *           measures the *provider*, not the binding: call overhead is noise.
 *   ddot    O(n) work on a short vector. Reports ns/call. Here per-call
 *           overhead is most of the measurement, which is what makes the
 *           binding modes distinguishable at all.
 *
 * Usage:
 *   blas_bench [--sizes=64,128,...] [--dot-n=N] [--reps=N] [--threads=N]
 *              [--label=TEXT] [--csv] [--provider=PATH]   (dynamic mode only)
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(BENCH_DYNAMIC)
#include <dlfcn.h>
#endif

#if defined(BENCH_DISPATCH) || defined(BENCH_STATIC)
#include <blasius/blasius.h>
#endif

#if defined(BENCH_STATIC)
#include <dlfcn.h>
#endif

#define ROW_MAJOR 101
#define NO_TRANS  111

/* ------------------------------------------------------------------ binding */

static const char* g_binding = "?";
static const char* g_provider = "(link-time)";

/* The call site itself differs per mode, deliberately: the static and
 * dispatched builds issue an ordinary direct call (to the provider's PLT entry
 * and to the blasius_ stub respectively), while the dynamic build calls through the
 * function pointer it resolved. Routing all three through a pointer would have
 * hidden exactly the difference being measured. */
#if defined(BENCH_DYNAMIC)
#define DGEMM_CALL(...) g_dgemm(__VA_ARGS__)
#define DDOT_CALL(...)  g_ddot(__VA_ARGS__)
#else
#define DGEMM_CALL(...) cblas_dgemm(__VA_ARGS__)
#define DDOT_CALL(...)  cblas_ddot(__VA_ARGS__)
#endif

#if defined(BENCH_DYNAMIC)
typedef void (*dgemm_fn)(int, int, int, int, int, int, double, const double*, int, const double*, int, double, double*, int);
typedef double (*ddot_fn)(int, const double*, int, const double*, int);

static dgemm_fn g_dgemm = NULL;
static ddot_fn g_ddot = NULL;
static void* g_handle = NULL;

/* Symbol mangling has to be replicated by hand here — the whole point of the
 * comparison. BLASIUS_BLAS_PREFIX/SUFFIX are reused as the source of truth so
 * both modes are pointed at the same library by the same environment. */
static void* load_symbol(const char* base) {
    const char* prefix = getenv("BLASIUS_BLAS_PREFIX");
    const char* suffix = getenv("BLASIUS_BLAS_SUFFIX");
    char name[256];

    snprintf(name, sizeof(name), "%s%s%s", prefix ? prefix : "", base, suffix ? suffix : "");
    void* symbol = dlsym(g_handle, name);
    if (!symbol) { fprintf(stderr, "dlsym('%s') failed: %s\n", name, dlerror()); }
    return symbol;
}

static int bind_provider(const char* path) {
    g_handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!g_handle) {
        fprintf(stderr, "dlopen('%s') failed: %s\n", path, dlerror());
        return 1;
    }
    g_dgemm = (dgemm_fn)load_symbol("cblas_dgemm");
    g_ddot = (ddot_fn)load_symbol("cblas_ddot");
    g_provider = path;
    return (g_dgemm && g_ddot) ? 0 : 1;
}

/* Thread control has to be rediscovered per provider family, and getting it
 * right is harder than it looks — see resolve_thread_api() below. This is the
 * code BLASius replaces with blasius_set_num_threads(). */
static void* sym_mangled(const char* base) {
    const char* prefix = getenv("BLASIUS_BLAS_PREFIX");
    const char* suffix = getenv("BLASIUS_BLAS_SUFFIX");
    char name[256];
    snprintf(name, sizeof(name), "%s%s%s", prefix ? prefix : "", base, suffix ? suffix : "");
    return dlsym(g_handle, name);
}

static void* sym_raw(const char* name) { return dlsym(g_handle, name); }

#endif /* BENCH_DYNAMIC */

#if defined(BENCH_STATIC)
static int bind_provider(const char* path) {
    (void)path; /* bound at link time; nothing happens at run time */
    return 0;
}

/* Same rediscovery problem as the dynamic mode, one scope up: the provider is
 * already in the process, so RTLD_DEFAULT finds its control API. A link-time
 * provider is never symbol-mangled, so both lookups are the same here. */
static void* sym_mangled(const char* base) { return dlsym(RTLD_DEFAULT, base); }
static void* sym_raw(const char* name) { return dlsym(RTLD_DEFAULT, name); }

#endif /* BENCH_STATIC */

#if defined(BENCH_STATIC) || defined(BENCH_DYNAMIC)
/* Which control API actually works for the provider in hand.
 *
 * The trap: an OpenBLAS built against OpenMP exports openblas_set_num_threads
 * but it is a *no-op* there — and openblas_get_num_threads() still echoes back
 * whatever you passed, so the mistake is invisible unless you time something.
 * openblas_get_parallel() distinguishes the builds: 0 sequential, 1 pthreads,
 * 2 OpenMP. Distribution OpenBLAS packages are frequently the OpenMP build;
 * the numpy/scipy wheels are the pthreads build.
 */
static const char* g_thread_api = "none";

static void resolve_thread_api(void (**setter)(int), int (**getter)(void)) {
    int (*parallel)(void) = (int (*)(void))sym_mangled("openblas_get_parallel");
    void (*ob_set)(int) = (void (*)(int))sym_mangled("openblas_set_num_threads");
    int (*ob_get)(void) = (int (*)(void))sym_mangled("openblas_get_num_threads");
    void (*mkl_set)(int) = (void (*)(int))sym_raw("MKL_Set_Num_Threads");
    int (*mkl_get)(void) = (int (*)(void))sym_raw("MKL_Get_Max_Threads");
    void (*omp_set)(int) = (void (*)(int))sym_raw("omp_set_num_threads");
    int (*omp_get)(void) = (int (*)(void))sym_raw("omp_get_max_threads");

    const int openmp_openblas = (parallel && parallel() == 2);

    *setter = NULL;
    *getter = NULL;
    if (ob_set && ob_get && !openmp_openblas) {
        g_thread_api = "openblas";
        *setter = ob_set;
        *getter = ob_get;
    } else if (mkl_set && mkl_get) {
        g_thread_api = "mkl";
        *setter = mkl_set;
        *getter = mkl_get;
    } else if (omp_set && omp_get) {
        g_thread_api = openmp_openblas ? "openmp (openblas built with openmp)" : "openmp";
        *setter = omp_set;
        *getter = omp_get;
    }
}

static void set_threads(int n) {
    void (*setter)(int);
    int (*getter)(void);
    resolve_thread_api(&setter, &getter);
    if (setter) { setter(n); }
}

static int get_threads(void) {
    void (*setter)(int);
    int (*getter)(void);
    resolve_thread_api(&setter, &getter);
    return getter ? getter() : -1;
}
#endif /* BENCH_STATIC || BENCH_DYNAMIC */

#if defined(BENCH_DISPATCH)
static int bind_provider(const char* path) {
    (void)path; /* selection comes from BLASIUS_* / the default search */
    const char* configured = getenv("BLASIUS_BLAS_LIB");
    g_provider = configured ? configured : "(default search)";
    return 0;
}

/* One endpoint, every provider family, mangling handled internally. */
static const char* g_thread_api = "blasius_set_num_threads";
static void set_threads(int n) { blasius_set_num_threads(n); }
static int get_threads(void) { return blasius_get_num_threads(); }
#endif /* BENCH_DISPATCH */

/* -------------------------------------------------------------------- timing */

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + 1e-9 * (double)ts.tv_nsec;
}

static void fill(double* v, size_t n, unsigned seed) {
    /* Deterministic, and values in [0,1) so sums stay well-conditioned. */
    for (size_t i = 0; i < n; ++i) {
        seed = seed * 1103515245u + 12345u;
        v[i] = (double)((seed >> 16) & 0x7fff) / 32768.0;
    }
}

/* ------------------------------------------------------------------- kernels */

typedef struct {
    const char* kernel;
    long size;
    const char* metric;
    double value;
} result;

static result bench_dgemm(long n, int reps) {
    const size_t elems = (size_t)n * (size_t)n;
    double* a = malloc(elems * sizeof(double));
    double* b = malloc(elems * sizeof(double));
    double* c = malloc(elems * sizeof(double));
    result r = {"dgemm", n, "GFLOP/s", 0.0};

    if (!a || !b || !c) {
        fprintf(stderr, "allocation failed for n=%ld\n", n);
        free(a);
        free(b);
        free(c);
        return r;
    }
    fill(a, elems, 1u);
    fill(b, elems, 2u);
    memset(c, 0, elems * sizeof(double));

    /* Warm-up: first call pays for lazy provider load, symbol resolution and
     * the provider's own kernel selection. Excluded deliberately — it is a
     * one-off, and section "startup cost" below measures it on its own. */
    DGEMM_CALL(ROW_MAJOR, NO_TRANS, NO_TRANS, (int)n, (int)n, (int)n, 1.0, a, (int)n, b, (int)n, 0.0, c, (int)n);

    double best = 1e30;
    for (int i = 0; i < reps; ++i) {
        const double t0 = now_seconds();
        DGEMM_CALL(ROW_MAJOR, NO_TRANS, NO_TRANS, (int)n, (int)n, (int)n, 1.0, a, (int)n, b, (int)n, 0.0, c, (int)n);
        const double dt = now_seconds() - t0;
        if (dt < best) { best = dt; }
    }

    const double flops = 2.0 * (double)n * (double)n * (double)n;
    r.value = flops / best * 1e-9;

    free(a);
    free(b);
    free(c);
    return r;
}

static result bench_ddot(long n, int reps) {
    double* x = malloc((size_t)n * sizeof(double));
    double* y = malloc((size_t)n * sizeof(double));
    result r = {"ddot", n, "ns/call", 0.0};

    if (!x || !y) {
        fprintf(stderr, "allocation failed for n=%ld\n", n);
        free(x);
        free(y);
        return r;
    }
    fill(x, (size_t)n, 3u);
    fill(y, (size_t)n, 4u);

    volatile double sink = 0.0;
    sink += DDOT_CALL((int)n, x, 1, y, 1); /* warm-up */

    double best = 1e30;
    const int inner = 10000;
    for (int i = 0; i < reps; ++i) {
        const double t0 = now_seconds();
        for (int j = 0; j < inner; ++j) {
            sink += DDOT_CALL((int)n, x, 1, y, 1);
        }
        const double dt = now_seconds() - t0;
        if (dt < best) { best = dt; }
    }
    r.value = best / inner * 1e9;

    free(x);
    free(y);
    return r;
}

/* Cost of the very first BLAS call in the process. For the dispatched build
 * this is where the lazy provider load and the first symbol resolution happen,
 * so it is the honest place to account for BLASius' startup cost — the
 * explicit bind step below measures nothing for that mode. */
static double first_call_ms(void) {
    double x[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    double y[8] = {8, 7, 6, 5, 4, 3, 2, 1};
    volatile double sink;

    const double t0 = now_seconds();
    sink = DDOT_CALL(8, x, 1, y, 1);
    const double elapsed = now_seconds() - t0;
    (void)sink;
    return elapsed * 1e3;
}

/* ------------------------------------------------------------------- driver */

int main(int argc, char** argv) {
    long sizes[16] = {128, 256, 512, 1024};
    int num_sizes = 4;
    long dot_n = 64;
    int reps = 5;
    int threads = 1;
    int csv = 0;
    const char* label = NULL;
    const char* provider_path = getenv("BLASIUS_BLAS_LIB");

    for (int i = 1; i < argc; ++i) {
        if (strncmp(argv[i], "--sizes=", 8) == 0) {
            num_sizes = 0;
            for (char* tok = strtok(argv[i] + 8, ","); tok && num_sizes < 16; tok = strtok(NULL, ",")) {
                sizes[num_sizes++] = strtol(tok, NULL, 10);
            }
        } else if (strncmp(argv[i], "--dot-n=", 8) == 0) {
            dot_n = strtol(argv[i] + 8, NULL, 10);
        } else if (strncmp(argv[i], "--reps=", 7) == 0) {
            reps = (int)strtol(argv[i] + 7, NULL, 10);
        } else if (strncmp(argv[i], "--threads=", 10) == 0) {
            threads = (int)strtol(argv[i] + 10, NULL, 10);
        } else if (strncmp(argv[i], "--label=", 8) == 0) {
            label = argv[i] + 8;
        } else if (strncmp(argv[i], "--provider=", 11) == 0) {
            provider_path = argv[i] + 11;
        } else if (strcmp(argv[i], "--csv") == 0) {
            csv = 1;
        } else {
            fprintf(stderr, "unknown argument: %s\n", argv[i]);
            return 2;
        }
    }

#if defined(BENCH_STATIC)
    g_binding = "static";
#elif defined(BENCH_DYNAMIC)
    g_binding = "dynamic";
    if (!provider_path) {
        fprintf(stderr, "dynamic mode needs --provider=PATH or BLASIUS_BLAS_LIB\n");
        return 2;
    }
#elif defined(BENCH_DISPATCH)
    g_binding = "dispatched";
#else
#error "define BENCH_STATIC, BENCH_DYNAMIC or BENCH_DISPATCH"
#endif

    /* Explicit binding work: dlopen + dlsym in dynamic mode, nothing at all in
     * the other two (static bound at link time, dispatched binds lazily). */
    const double bind_start = now_seconds();
    if (bind_provider(provider_path) != 0) { return 1; }
    const double bind_ms = (now_seconds() - bind_start) * 1e3;

    /* Before set_threads(), so the lazy dispatched load lands here and is
     * accounted for rather than hidden inside a thread-control call. */
    const double first_ms = first_call_ms();

    set_threads(threads);
    const int effective_threads = get_threads();

    const char* provider_name = label ? label : g_provider;

    if (!csv) {
        printf("binding     %s\n", g_binding);
        printf("provider    %s\n", provider_name);
        printf("threads     requested %d via %s, reports %d\n", threads, g_thread_api, effective_threads);
        printf("bind cost   %.3f ms (explicit)  %.3f ms (first call)\n\n", bind_ms, first_ms);
        printf("  %-8s %6s %12s  %s\n", "kernel", "size", "value", "metric");
    }

    result results[20];
    int count = 0;
    for (int i = 0; i < num_sizes; ++i) {
        results[count++] = bench_dgemm(sizes[i], reps);
    }
    results[count++] = bench_ddot(dot_n, reps);

    for (int i = 0; i < count; ++i) {
        if (csv) {
            printf("%s,%s,%d,%s,%ld,%s,%.4f\n", g_binding, provider_name, effective_threads, results[i].kernel, results[i].size,
                   results[i].metric, results[i].value);
        } else {
            printf("  %-8s %6ld %12.3f  %s\n", results[i].kernel, results[i].size, results[i].value, results[i].metric);
        }
    }
    if (csv) {
        printf("%s,%s,%d,bind,0,ms,%.4f\n", g_binding, provider_name, effective_threads, bind_ms);
        printf("%s,%s,%d,firstcall,0,ms,%.4f\n", g_binding, provider_name, effective_threads, first_ms);
    } else {
        printf("\n");
    }
    return 0;
}
