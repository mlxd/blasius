/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file probe.c
 * @brief Self-checking probe for the BLASius test allocator.
 *
 * Each mode runs one scenario and exits 0 on success; CTest runs it under
 * LD_PRELOAD with the environment the mode expects. Usage: ta_probe <mode>
 * [arg].
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../blasius_test_nocore.h"
#include "blasius_test_alloc.h"

void* ta_helper_malloc(size_t n);
void* ta_helper_calloc(size_t n, size_t m);
void* ta_helper_realloc(void* q, size_t n);
int ta_helper_posix_memalign(void** out, size_t a, size_t n);
void* ta_helper_aligned_alloc(size_t a, size_t n);
void ta_helper_free(void* p);

#define CHECK(c)                                                                           \
    do {                                                                                   \
        if (!(c)) {                                                                        \
            fprintf(stderr, "ta_probe: CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #c); \
            exit(1);                                                                       \
        }                                                                                  \
    } while (0)

/* Calls through volatile pointers so the compiler cannot elide pairs. */
static void* (*volatile vmalloc)(size_t) = malloc;
static void (*volatile vfree)(void*) = free;
static void* (*volatile vcalloc)(size_t, size_t) = calloc;
static void* (*volatile vrealloc)(void*, size_t) = realloc;

static blasius_ta_libstats stats_of(const char* substr) {
    blasius_ta_libstats s;
    memset(&s, 0, sizeof s);
    (void)blasius_ta_find(substr, &s);
    return s;
}

static int mode_api(void) {
    CHECK(blasius_ta_active());
    void* p = vmalloc(100);
    CHECK(p && malloc_usable_size(p) >= 100);
    memset(p, 0xAB, 100);
    unsigned char* q = vrealloc(p, 5000);
    CHECK(q && q != p);
    for (int i = 0; i < 100; i++) {
        CHECK(q[i] == 0xAB);
    }
    q = vrealloc(q, 10);
    CHECK(q && q[9] == 0xAB);
    CHECK(vrealloc(q, 0) == NULL);
    void* n = vrealloc(NULL, 32);
    CHECK(n);
    vfree(n);
    vfree(NULL);
    CHECK(malloc_usable_size(NULL) == 0);

    void* z = vmalloc(4096);
    memset(z, 0xFF, 4096);
    vfree(z);
    unsigned char* c = vcalloc(512, 8); /* reuses the dirty class */
    CHECK(c);
    for (int i = 0; i < 4096; i++) {
        CHECK(c[i] == 0);
    }
    vfree(c);
    errno = 0;
    CHECK(vcalloc(SIZE_MAX / 2, 4) == NULL && errno == ENOMEM);
    CHECK(vmalloc(0) != NULL);

    for (size_t a = 16; a <= 8192; a <<= 1) {
        void* m = NULL;
        CHECK(posix_memalign(&m, a, 100) == 0 && ((uintptr_t)m % a) == 0);
        vfree(m);
        m = aligned_alloc(a, 128);
        CHECK(m && ((uintptr_t)m % a) == 0);
        vfree(m);
        m = memalign(a, 77);
        CHECK(m && ((uintptr_t)m % a) == 0);
        vfree(m);
    }
    void* m = NULL;
    CHECK(posix_memalign(&m, 3, 8) == EINVAL);
    CHECK(posix_memalign(&m, 24, 8) == EINVAL);
    errno = 0;
    CHECK(aligned_alloc(48, 8) == NULL && errno == EINVAL);
    long page = sysconf(_SC_PAGESIZE);
    m = valloc(10);
    CHECK(m && ((uintptr_t)m % (size_t)page) == 0);
    vfree(m);
    m = pvalloc(10);
    CHECK(m && ((uintptr_t)m % (size_t)page) == 0 && malloc_usable_size(m) >= (size_t)page);
    vfree(m);
    m = reallocarray(NULL, 10, 10);
    CHECK(m);
    vfree(m);
    return 0;
}

static int mode_counters(void) {
    CHECK(blasius_ta_active());
    blasius_ta_reset();
    void* a[5];
    for (int i = 0; i < 5; i++) {
        a[i] = ta_helper_malloc(100);
    }
    blasius_ta_libstats h = stats_of("ta_helper");
    CHECK(h.allocs == 5 && h.alloc_bytes == 500);
    CHECK(h.live_blocks >= 5 && h.live_bytes >= 500);
    uint64_t live0 = h.live_blocks;

    ta_helper_free(a[0]);
    ta_helper_free(a[1]);
    h = stats_of("ta_helper");
    CHECK(h.frees == 2 && h.free_bytes == 200 && h.cross_frees == 0);
    CHECK(h.live_blocks == live0 - 2);

    /* The probe executable frees a block the helper allocated. */
    blasius_ta_libstats p0 = stats_of("ta_probe");
    vfree(a[2]);
    blasius_ta_libstats p1 = stats_of("ta_probe");
    h = stats_of("ta_helper");
    CHECK(p1.frees == p0.frees + 1 && p1.cross_frees == p0.cross_frees + 1);
    CHECK(h.live_blocks == live0 - 3);

    ta_helper_free(a[3]);
    ta_helper_free(a[4]);
    h = stats_of("ta_helper");
    CHECK(h.live_blocks == live0 - 5);

    blasius_ta_reset();
    h = stats_of("ta_helper");
    CHECK(h.allocs == 0 && h.frees == 0);
    CHECK(blasius_ta_nlibs() >= 4);
    return 0;
}

static int mode_misalign(int expect) {
    CHECK(blasius_ta_active());
    for (size_t sz = 1; sz < 5000; sz = sz * 3 + 1) {
        void* p = vmalloc(sz);
        CHECK(p && (int)((uintptr_t)p % 64) == expect);
        void* c = vcalloc(1, sz);
        CHECK(c && (int)((uintptr_t)c % 64) == expect);
        void* r = vrealloc(p, sz + 7);
        CHECK(r && (int)((uintptr_t)r % 64) == expect);
        vfree(r);
        vfree(c);
    }
    void* m = NULL;
    CHECK(posix_memalign(&m, 64, 10) == 0 && ((uintptr_t)m % 64) == 0);
    vfree(m);
    m = aligned_alloc(256, 10);
    CHECK(m && ((uintptr_t)m % 256) == 0);
    vfree(m);
    return 0;
}

static int mode_poison(int on) {
    CHECK(blasius_ta_active());
    unsigned char* p = vmalloc(256);
    memset(p, 0xAB, 256);
    vfree(p);
    /* The freed block stays in the allocator's arena, so the read is safe. */
    int poisoned = 1, kept = 1;
    for (int i = 0; i < 256; i++) {
        poisoned &= p[i] == 0xDD;
        kept &= p[i] == 0xAB;
    }
    if (on) {
        CHECK(poisoned);
    } else {
        CHECK(kept);
    }
    return 0;
}

static int mode_fail(const char* entry) {
    CHECK(blasius_ta_active());
    /* Env: BLASIUS_TA_FAIL_NTH=2, BLASIUS_TA_FAIL_LIB=ta_helper. The helper
     * makes calls 1 and 3 succeed and call 2 fail. */
    void* keep = ta_helper_malloc(8); /* call 1 */
    CHECK(keep);
    void *a = NULL, *b = NULL, *c = NULL;
    errno = 0;
    if (!strcmp(entry, "malloc")) {
        a = ta_helper_malloc(8);
        CHECK(a == NULL && errno == ENOMEM);
    } else if (!strcmp(entry, "calloc")) {
        a = ta_helper_calloc(2, 4);
        CHECK(a == NULL && errno == ENOMEM);
    } else if (!strcmp(entry, "realloc")) {
        memset(keep, 0x5A, 8);
        a = ta_helper_realloc(keep, 64);
        CHECK(a == NULL && errno == ENOMEM);
        CHECK(((unsigned char*)keep)[7] == 0x5A); /* original untouched */
    } else if (!strcmp(entry, "posix_memalign")) {
        void* out = (void*)0x1;
        CHECK(ta_helper_posix_memalign(&out, 64, 8) == ENOMEM);
        CHECK(out == (void*)0x1);
    } else if (!strcmp(entry, "aligned_alloc")) {
        a = ta_helper_aligned_alloc(64, 64);
        CHECK(a == NULL && errno == ENOMEM);
    } else {
        return 2;
    }
    CHECK(blasius_ta_failures() == 1);
    b = ta_helper_malloc(8); /* call 3: one shot, succeeds */
    c = ta_helper_malloc(8);
    CHECK(b && c && blasius_ta_failures() == 1);
    /* Other libraries are not counted: the probe itself never fails. */
    void* own = vmalloc(8);
    CHECK(own);
    vfree(own);
    ta_helper_free(b);
    ta_helper_free(c);
    ta_helper_free(keep);
    return 0;
}

static int mode_fail_api(void) {
    CHECK(blasius_ta_active());
    uint64_t base = blasius_ta_failures();
    blasius_ta_fail_nth(3, "ta_helper");
    void *p1 = ta_helper_malloc(8), *p2 = ta_helper_malloc(8);
    void *p3 = ta_helper_malloc(8), *p4 = ta_helper_malloc(8);
    CHECK(p1 && p2 && !p3 && p4);
    CHECK(blasius_ta_failures() == base + 1);
    ta_helper_free(p1);
    ta_helper_free(p2);
    ta_helper_free(p4);
    blasius_ta_fail_nth(1, "ta_helper");
    blasius_ta_fail_nth(0, NULL); /* disarm */
    void* p5 = ta_helper_malloc(8);
    CHECK(p5);
    ta_helper_free(p5);
    return 0;
}

/* Run fn in a child; require SIGABRT and `needle` + `lib` in its stderr. */
static int abort_case(void (*fn)(void), const char* needle, const char* lib) {
    CHECK(blasius_ta_active());
    int fds[2];
    CHECK(pipe(fds) == 0);
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        dup2(fds[1], 2);
        close(fds[0]);
        close(fds[1]);
        blasius_test_no_core_dumps(); /* the abort is the point; no core */
        fn();
        _exit(0); /* reaching here means no abort */
    }
    close(fds[1]);
    char buf[2048];
    size_t n = 0;
    ssize_t r;
    while ((r = read(fds[0], buf + n, sizeof buf - 1 - n)) > 0) {
        n += (size_t)r;
    }
    buf[n] = 0;
    int st = 0;
    CHECK(waitpid(pid, &st, 0) == pid);
    if (!(WIFSIGNALED(st) && WTERMSIG(st) == SIGABRT) || !strstr(buf, needle) || !strstr(buf, lib)) {
        fprintf(stderr, "ta_probe: status=%d stderr=[%s]\n", st, buf);
        return 1;
    }
    return 0;
}

static char foreign_storage[64];
static void do_foreign_free(void) { ta_helper_free(foreign_storage); }
static void do_double_free(void) {
    void* p = ta_helper_malloc(16);
    ta_helper_free(p);
    ta_helper_free(p);
}
static void do_interior_free(void) {
    char* p = ta_helper_malloc(64);
    ta_helper_free(p + 8);
}
static void do_foreign_usable_size(void) { (void)malloc_usable_size(foreign_storage); }

struct thr {
    int id;
    int ok;
};

static void* thread_main(void* arg) {
    struct thr* t = arg;
    unsigned seed = (unsigned)t->id * 2654435761u + 1;
    void* slots[64] = {0};
    unsigned char tags[64];
    size_t sizes[64];
    t->ok = 1;
    for (int it = 0; it < 20000; it++) {
        seed = seed * 1103515245u + 12345u;
        unsigned i = (seed >> 8) & 63;
        if (slots[i]) {
            unsigned char* b = slots[i];
            for (size_t k = 0; k < sizes[i]; k += 17) {
                if (b[k] != tags[i]) { t->ok = 0; }
            }
            vfree(b);
            slots[i] = NULL;
        } else {
            sizes[i] = 1 + ((seed >> 14) % 3000);
            tags[i] = (unsigned char)(seed >> 4);
            slots[i] = vmalloc(sizes[i]);
            memset(slots[i], tags[i], sizes[i]);
        }
    }
    for (int i = 0; i < 64; i++) {
        vfree(slots[i]);
    }
    return NULL;
}

static int mode_threads(void) {
    CHECK(blasius_ta_active());
    blasius_ta_libstats before = stats_of("ta_probe");
    pthread_t th[8];
    struct thr t[8];
    for (int i = 0; i < 8; i++) {
        t[i].id = i + 1;
        CHECK(pthread_create(&th[i], NULL, thread_main, &t[i]) == 0);
    }
    for (int i = 0; i < 8; i++) {
        pthread_join(th[i], NULL);
        CHECK(t[i].ok);
    }
    blasius_ta_libstats after = stats_of("ta_probe");
    /* Everything the threads allocated was freed again. */
    CHECK(after.live_blocks <= before.live_blocks + 8 * 3); /* thread stacks' own bookkeeping */
    return 0;
}

/* dlopen/dlerror allocate inside libc/ld.so while the allocator runs. */
static int mode_dl(const char* helper_path) {
    CHECK(blasius_ta_active());
    void* bad = dlopen("/nonexistent/libnothing.so", RTLD_NOW);
    CHECK(bad == NULL && dlerror() != NULL);
    void* h = dlopen(helper_path, RTLD_NOW | RTLD_LOCAL);
    CHECK(h);
    void* (*hm)(size_t) = (void* (*)(size_t))dlsym(h, "ta_helper_malloc");
    CHECK(hm);
    void* p = hm(32);
    CHECK(p);
    vfree(p);
    CHECK(dlclose(h) == 0);
    for (int i = 0; i < 200; i++) {
        CHECK(dlopen("/nonexistent/libnothing.so", RTLD_NOW) == NULL);
        (void)dlerror();
    }
    return 0;
}

/* The allocator in force must be the one the matrix asked for. */
static int mode_active(const char* expect) {
    void* sym = dlsym(RTLD_DEFAULT, "malloc");
    Dl_info di;
    CHECK(sym && dladdr(sym, &di) && di.dli_fname);
    if (!strstr(di.dli_fname, expect)) {
        fprintf(stderr, "ta_probe: malloc resolves to %s, expected a name containing '%s'\n", di.dli_fname, expect);
        return 1;
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) { return 2; }
    const char* m = argv[1];
    const char* arg = argc > 2 ? argv[2] : "";
    if (!strcmp(m, "api")) { return mode_api(); }
    if (!strcmp(m, "counters")) { return mode_counters(); }
    if (!strcmp(m, "misalign")) { return mode_misalign(atoi(arg)); }
    if (!strcmp(m, "poison")) { return mode_poison(atoi(arg)); }
    if (!strcmp(m, "fail")) { return mode_fail(arg); }
    if (!strcmp(m, "fail-api")) { return mode_fail_api(); }
    if (!strcmp(m, "foreign-free")) { return abort_case(do_foreign_free, "foreign free", "ta_helper"); }
    if (!strcmp(m, "double-free")) { return abort_case(do_double_free, "double free", "ta_helper"); }
    if (!strcmp(m, "interior-free")) { return abort_case(do_interior_free, "invalid free", "ta_helper"); }
    if (!strcmp(m, "foreign-usable-size")) { return abort_case(do_foreign_usable_size, "foreign free", "ta_probe"); }
    if (!strcmp(m, "threads")) { return mode_threads(); }
    if (!strcmp(m, "dl")) { return mode_dl(arg); }
    if (!strcmp(m, "active")) { return mode_active(arg); }
    fprintf(stderr, "ta_probe: unknown mode %s\n", m);
    return 2;
}
