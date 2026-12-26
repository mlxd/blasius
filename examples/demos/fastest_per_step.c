// SPDX-License-Identifier: Apache-2.0
/**
 * @file fastest_per_step.c
 * @brief The fastest library for each step of one program.
 *
 * You've measured hundreds of things about each of a thousand samples, and many of those numbers
 * rise and fall together. You want the few patterns behind them, and to know how far each one stands
 * out from the noise. That's principal component analysis, and this is the quick way to do it for a
 * lot of data: look at a random mix of the samples first, then only work in the directions you saw.
 * Every pattern gets a score, close to 1 if it stands out and close to 0 if it's noise. We make the
 * data ourselves and hide three patterns in it, so you can see that it finds them.
 *
 * It takes products, a Cholesky factorisation, a QR and an SVD, and the library that's quickest at
 * one of those needn't be the quickest at the next. So we time each step on every provider we can
 * get, then run the whole job again with a Swap before each step that was faster on another one.
 *
 * ./fastest_per_step                          500 things, measured on 1000 samples
 * ./fastest_per_step 1500                     1500 things, on 3000 samples
 * ./fastest_per_step 1500 mkl /opt/libfoo.so  the same on these providers, as Provider specs
 *
 * The swapped run can take longer than you'd expect from its steps, and we print its time either way.
 * Each library has threads of its own, and after a call they stay awake for a while, on the cores
 * that the next library needs. These settings shorten that wait, for OpenBLAS's own threads, for
 * OpenMP's and for oneMKL's:
 *
 * OPENBLAS_THREAD_TIMEOUT=4 OMP_WAIT_POLICY=PASSIVE KMP_BLOCKTIME=0 ./fastest_per_step 1500
 *
 * They can slow a library down when it's on its own, so compare the swapped run with the best library
 * of a run without them. docs/tutorials/library-per-step.md goes through all of this.
 *
 * A Swap holds for the whole process, so do this from one thread.
 */
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include <blasius/blasius.h>

/* The standard CBLAS values: blasius.h takes plain integers. */
enum { COL_MAJOR = 102, NO_TRANS = 111, TRANS = 112, LOWER = 122, NON_UNIT = 131, LEFT = 141 };

enum { DEFAULT_SIZE = 500, MIN_SIZE = 10, MAX_SIZE = 10000, MAX_PROVIDERS = 8, REPEATS = 5, HIDDEN = 3, SHOWN = 5 };

static bool fail(const char* what, const char* why) {
    (void)fputs(what, stderr);
    (void)fputs(": ", stderr);
    (void)fputs(why, stderr);
    (void)fputs("\n", stderr);
    return false;
}

/* ---- the work ---- */

/* Matrices are column by column, as LAPACK wants them. */
typedef struct {
    int n;            /* the things you measured */
    int m;            /* the samples, 2 n */
    int k;            /* the directions we look at, n / 2 */
    double* x;        /* n x m: the data, one column for each sample */
    double* probe;    /* n x k: random numbers */
    double* gram;     /* n x n: x x^T with an allowance for noise, then its Cholesky factor */
    double* white;    /* n x m: x on a scale where a thing with large numbers counts no more than the others */
    double* mix;      /* m x k */
    double* basis;    /* n x k: the random look at the data, then perpendicular directions that span it */
    double* tau;      /* k */
    double* small;    /* k x m: white, seen along those directions only */
    double* s;        /* k: how strong each pattern is, the strongest first */
    double* u;        /* k x k: each pattern, in those directions */
    double* vt;       /* k x m: how much of each pattern is in each sample */
    double* expected; /* k: s of the first provider */
} job;

static int gram(job* j) {
    cblas_dsyrk(COL_MAJOR, LOWER, NO_TRANS, j->n, j->m, 1.0, j->x, j->n, 0.0, j->gram, j->n);
    for (size_t i = 0; i < (size_t)j->n; ++i) {
        j->gram[i * ((size_t)j->n + 1)] += j->n;
    }
    return 0;
}

static int factor(job* j) { return LAPACKE_dpotrf(COL_MAJOR, 'L', j->n, j->gram, j->n); }

static int solve(job* j) {
    cblas_dcopy(j->n * j->m, j->x, 1, j->white, 1);
    cblas_dtrsm(COL_MAJOR, LEFT, LOWER, NO_TRANS, NON_UNIT, j->n, j->m, 1.0, j->gram, j->n, j->white, j->n);
    return 0;
}

static int sample(job* j) {
    cblas_dgemm(COL_MAJOR, TRANS, NO_TRANS, j->m, j->k, j->n, 1.0, j->white, j->n, j->probe, j->n, 0.0, j->mix, j->m);
    cblas_dgemm(COL_MAJOR, NO_TRANS, NO_TRANS, j->n, j->k, j->m, 1.0, j->white, j->n, j->mix, j->m, 0.0, j->basis, j->n);
    return 0;
}

static int qr(job* j) {
    const int info = LAPACKE_dgeqrf(COL_MAJOR, j->n, j->k, j->basis, j->n, j->tau);
    return info != 0 ? info : LAPACKE_dorgqr(COL_MAJOR, j->n, j->k, j->k, j->basis, j->n, j->tau);
}

static int project(job* j) {
    cblas_dgemm(COL_MAJOR, TRANS, NO_TRANS, j->k, j->m, j->n, 1.0, j->basis, j->n, j->white, j->n, 0.0, j->small, j->k);
    return 0;
}

static int svd(job* j) { return LAPACKE_dgesdd(COL_MAJOR, 'S', j->k, j->m, j->small, j->k, j->s, j->u, j->k, j->vt, j->k); }

typedef struct {
    const char* name;
    int (*run)(job*); /* 0, or LAPACK's error number */
} step;

static const step steps[] = {
    {"gram",    gram   },
    {"factor",  factor },
    {"solve",   solve  },
    {"sample",  sample },
    {"qr",      qr     },
    {"project", project},
    {"svd",     svd    },
};
enum { STEPS = sizeof steps / sizeof steps[0] };

/* The next number between -1 and 1 of a sequence that is the same on every machine. */
static double noise(long long* state) {
    *state = *state * 48271 % 2147483647;
    return (2.0 * (double)*state / 2147483647) - 1;
}

static bool make_job(job* j, int size) {
    const size_t n = (size_t)size;
    const size_t m = 2 * n;
    const size_t k = n / 2;
    double* memory = calloc((2 * n * m) + (2 * n * k) + (n * n) + (3 * m * k) + (k * k) + (3 * k), sizeof(double));
    if (memory == NULL) { return fail("make_job", "not enough memory"); }
    *j = (job){.n = size, .m = 2 * size, .k = size / 2, .x = memory};
    j->probe = j->x + (n * m);
    j->gram = j->probe + (n * k);
    j->white = j->gram + (n * n);
    j->mix = j->white + (n * m);
    j->basis = j->mix + (m * k);
    j->tau = j->basis + (n * k);
    j->small = j->tau + k;
    j->s = j->small + (k * m);
    j->u = j->s + k;
    j->vt = j->u + (k * k);
    j->expected = j->vt + (k * m);

    /* The noise, then the hidden patterns on top of it, each weaker than the one before. */
    long long state = 1;
    double* x = j->x;
    for (int column = 0; column < j->m; ++column) {
        for (int row = 0; row < j->n; ++row, ++x) {
            *x = 0.3 * noise(&state);
            for (int h = 1; h <= HIDDEN; ++h) {
                *x += cos(h * row) * cos(h * column) / h;
            }
        }
    }
    for (size_t i = 0; i < n * k; ++i) {
        j->probe[i] = noise(&state);
    }
    return true;
}

/* ---- the providers ---- */

typedef struct {
    const char* text;
    blasius_provider_spec spec;
    char storage[1024]; /* holds the strings of `spec` */
} provider;

/* Swap to a provider. */
static blasius_status use(const provider* p) {
    const blasius_status status = blasius_set_provider(BLASIUS_DENSE_LP64, &p->spec);
    return status == BLASIUS_STATUS_SWAPPED_WITH_BYPASS ? BLASIUS_STATUS_OK : status;
}

/* Keep those of the `count` Provider specs that work here. The named lookup opens each one and makes it ready for a Swap.
 * A library needs cblas_ddot for that. Whatever else it doesn't have, the baseline serves. */
static int find_providers(char* const* texts, int count, provider* found) {
    int n = 0;
    for (int i = 0; i < count; ++i) {
        provider* p = &found[n];
        p->text = texts[i];
        blasius_status status = blasius_provider_spec_parse(p->text, &p->spec, p->storage, sizeof p->storage, NULL);
        void (*routine)(void) = NULL;
        if (status == BLASIUS_STATUS_OK) { status = blasius_lookup_named(&p->spec, BLASIUS_WIDTH_LP64, "cblas_ddot", &routine); }
        if (status == BLASIUS_STATUS_OK) {
            printf("[%d] %s\n", ++n, p->text);
        } else {
            printf("not available: %s (%s)\n", p->text, blasius_status_string(status));
        }
    }
    return n;
}

/* ---- the timing ---- */

typedef struct {
    double seconds[STEPS];
    double total;
} timing;

static double now(void) {
    struct timespec t;
    (void)clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (1e-9 * (double)t.tv_nsec);
}

/* Run every step once, step s on providers[plan[s]]. The time of a Swap counts as part of the step. */
static bool run_once(job* j, const provider* providers, const int* plan, timing* t) {
    static int active = -1;
    t->total = 0;
    for (int s = 0; s < STEPS; ++s) {
        const double start = now();
        if (plan[s] != active) {
            const blasius_status status = use(&providers[plan[s]]);
            if (status != BLASIUS_STATUS_OK) { return fail(providers[plan[s]].text, blasius_status_string(status)); }
            active = plan[s];
        }
        if (steps[s].run(j) != 0) { return fail(steps[s].name, "LAPACK reports an error"); }
        t->seconds[s] = now() - start;
        t->total += t->seconds[s];
    }
    return true;
}

/* The fastest of a few whole runs, after one that does not count. */
static bool best_run(job* j, const provider* providers, const int* plan, timing* best) {
    if (!run_once(j, providers, plan, best) || !run_once(j, providers, plan, best)) { return false; }
    for (int i = 1; i < REPEATS; ++i) {
        timing t;
        if (!run_once(j, providers, plan, &t)) { return false; }
        if (t.total < best->total) { *best = t; }
    }
    return true;
}

/* Every provider must find the same strengths, all of them, to within 1e-9. They lie between 0 and 1. */
static bool same_patterns(const job* j) {
    for (int i = 0; i < j->k; ++i) {
        const double off = fabs(j->s[i] - j->expected[i]);
        if (isnan(off) || off > 1e-9) { return fail("a provider", "it finds other patterns than the first one"); }
    }
    return true;
}

/* The table: a column for each provider, then the swapped run if there was one. */
static void print_table(const timing* columns, int count, bool swapped, const int* plan) {
    const int width = count + (swapped ? 1 : 0);
    printf("%-10s", "");
    for (int i = 0; i < count; ++i) {
        printf("        [%d]", i + 1);
    }
    puts(swapped ? "    swapped  runs on" : "");
    for (int s = 0; s < STEPS; ++s) {
        printf("%-10s", steps[s].name);
        for (int c = 0; c < width; ++c) {
            printf(" %10.4f", columns[c].seconds[s] * 1e3);
        }
        if (swapped) { printf("  [%d]", plan[s] + 1); }
        puts("");
    }
    printf("%-10s", "total");
    for (int c = 0; c < width; ++c) {
        printf(" %10.4f", columns[c].total * 1e3);
    }
    puts("\n");
}

/* ---- the program ---- */

static bool compare(job* j, const provider* providers, int count) {
    /* Each provider on its own, and which of them is the fastest at each step. */
    timing columns[MAX_PROVIDERS + 1];
    int best = 0;
    int fastest[STEPS] = {0};
    for (int i = 0; i < count; ++i) {
        int plan[STEPS];
        for (int s = 0; s < STEPS; ++s) {
            plan[s] = i;
        }
        if (!best_run(j, providers, plan, &columns[i])) { return false; }
        for (int d = 0; i == 0 && d < j->k; ++d) {
            j->expected[d] = j->s[d];
        }
        if (!same_patterns(j)) { return false; }
        if (columns[i].total < columns[best].total) { best = i; }
        for (int s = 0; s < STEPS; ++s) {
            if (columns[i].seconds[s] < columns[fastest[s]].seconds[s]) { fastest[s] = i; }
        }
    }

    const bool swapped = count > 1;
    if (swapped && !(best_run(j, providers, fastest, &columns[count]) && same_patterns(j))) { return false; }

    printf("\n%d things measured on %d samples; milliseconds, the best of %d runs\n", j->n, j->m, REPEATS);
    print_table(columns, count, swapped, fastest);
    if (swapped) {
        bool one_for_all = true;
        for (int s = 0; s < STEPS; ++s) {
            if (fastest[s] != best) { one_for_all = false; }
        }
        if (one_for_all) { puts("One provider was the fastest at every step, so the swapped run has no Swap in it."); }
        const double ratio = columns[count].total / columns[best].total;
        printf("The swapped run took %.2f times as long as [%d], the fastest single provider.\n", ratio, best + 1);
    } else {
        puts("Only one provider is available, so there is nothing to choose.");
    }
    return true;
}

/* The strongest patterns, each with the sample that has the most of it. */
static void print_patterns(const job* j) {
    puts("\npattern       score  most of it in");
    for (int i = 0; i < SHOWN; ++i) {
        printf("%7d  %.8f  sample %zu\n", i + 1, j->s[i] * j->s[i], cblas_idamax(j->m, j->vt + i, j->k));
    }
}

/* A size that makes sense, or 0. */
static int size_argument(const char* text) {
    char* end = NULL;
    errno = 0;
    const long value = strtol(text, &end, 10);
    return errno == 0 && *end == '\0' && value >= MIN_SIZE && value <= MAX_SIZE ? (int)value : 0;
}

int main(int argc, char** argv) {
    const int size = argc > 1 ? size_argument(argv[1]) : DEFAULT_SIZE;
    if (size == 0 || argc - 2 > MAX_PROVIDERS) {
        (void)fputs("usage: fastest_per_step [<size, from 10 to 10000> [<up to 8 Provider specs>]]\n", stderr);
        return 2;
    }

    char* known[] = {"shipped-baseline", "openblas", "mkl", "aocl", "armpl", "accelerate"};
    static provider providers[MAX_PROVIDERS];
    const int count =
        argc > 2 ? find_providers(argv + 2, argc - 2, providers) : find_providers(known, sizeof known / sizeof known[0], providers);
    if (count == 0) {
        (void)fputs("There is no provider to run on.\n", stderr);
        return 1;
    }

    job j;
    if (!make_job(&j, size)) { return 1; }
    const bool done = compare(&j, providers, count);
    if (done) { print_patterns(&j); }
    free(j.x);
    return done ? 0 : 1;
}
