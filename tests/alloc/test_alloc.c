/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_alloc.c
 * @brief BLASius test allocator: an interposing malloc family for tests.
 *
 * Load it with LD_PRELOAD. Test tree only; never installed or shipped.
 *
 *  - Strict ownership: free/realloc/malloc_usable_size of a pointer this
 *    allocator did not return (foreign, interior, or already freed)
 *    aborts, and the message names the calling library (dladdr on the
 *    return address).
 *  - Per-library counters, keyed by the library that made the call.
 *  - Env knobs (read once, in a constructor):
 *      BLASIUS_TA_MISALIGN=<k>   plain malloc/calloc/realloc results satisfy
 *                                ptr % 64 == k (k a multiple of 16, < 64).
 *                                Explicit-alignment APIs stay exact.
 *      BLASIUS_TA_POISON=1       fill freed blocks with 0xDD.
 *      BLASIUS_TA_FAIL_NTH=<n>   the n-th allocation fails (ENOMEM), one shot.
 *      BLASIUS_TA_FAIL_LIB=<s>   count only calls from libraries whose
 *                                basename contains <s>.
 *  - realloc always moves (when the size is non-zero), so stale pointers
 *    into the old block surface.
 *
 * Self-recursion: nothing here calls malloc. dladdr may allocate, so a
 * thread-local guard routes nested calls to an uncounted "[internal]"
 * bucket and skips the dladdr lookup. The arena is one mmap reservation;
 * if that fails, a fixed static bootstrap arena is used instead.
 *
 * Build notes: preload only. The thread-local guard uses the
 * initial-exec model, which a later dlopen of this library cannot satisfy.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "blasius_test_alloc.h"

#define EXPORT       __attribute__((visibility("default")))

#define HDR          64u
#define MIN_CLASS    7u
#define NCLASS       48u
#define MAXLIBS      128u
#define LIB_INTERNAL 0u
#define LIB_UNKNOWN  1u
#define BOOT_SIZE    (1u << 20)
#define POISON_BYTE  0xDD
#define CACHE_SLOTS  4096u
#define ADDR_MASK    ((UINT64_C(1) << 48) - 1)
#define MAGIC_LIVE   UINT64_C(0xB1A51A5C0FFEE001)
#define MAGIC_FREE   UINT64_C(0xB1A51A5DEADBEEF2)
#define FLAG_FRESH   1u

struct hdr {
    uint64_t magic;   /* MAGIC_x ^ address of this header */
    uint64_t req;     /* requested size */
    struct hdr* next; /* free-list link */
    uint32_t cls;
    uint32_t off;   /* user pointer minus block start */
    uint32_t owner; /* library index that allocated it */
    uint32_t flags;
};
_Static_assert(sizeof(struct hdr) <= HDR, "header too large");

struct lib {
    char name[BLASIUS_TA_NAME_LEN];
    const char* base;
    _Atomic uint64_t allocs, frees, abytes, fbytes, xfrees, lblocks, lbytes;
    _Atomic int fail_match;
};

static struct lib libs[MAXLIBS];
static _Atomic size_t nlibs;
static atomic_flag lib_lock = ATOMIC_FLAG_INIT;
static _Atomic uint64_t cache[CACHE_SLOTS];

static atomic_flag heap_lock = ATOMIC_FLAG_INIT;
static char *arena_base, *arena_end, *arena_cur;
static struct hdr* free_head[NCLASS];
static char boot_arena[BOOT_SIZE] __attribute__((aligned(4096)));

static _Atomic unsigned knob_misalign;
static _Atomic int knob_poison;
static _Atomic uint64_t fail_n, fail_cnt, fail_injected;
static char fail_filter[64];

static __thread int in_hook __attribute__((tls_model("initial-exec")));

/* ---- tiny helpers that never allocate ---- */

static void spin_lock(atomic_flag* f) {
    unsigned spins = 0;
    while (atomic_flag_test_and_set_explicit(f, memory_order_acquire)) {
        if (++spins > 64) { sched_yield(); }
    }
}

static void spin_unlock(atomic_flag* f) { atomic_flag_clear_explicit(f, memory_order_release); }

static size_t cstr_len(const char* s) {
    size_t n = 0;
    while (s[n]) {
        n++;
    }
    return n;
}

struct msg {
    char buf[1024];
    size_t n;
};

static void put_str(struct msg* m, const char* s) {
    while (*s && m->n + 1 < sizeof m->buf) {
        m->buf[m->n++] = *s++;
    }
}

static void put_hex(struct msg* m, uintptr_t v) {
    char tmp[2 + 2 * sizeof v + 1];
    size_t i = sizeof tmp;
    tmp[--i] = 0;
    do {
        tmp[--i] = "0123456789abcdef"[v & 15];
        v >>= 4;
    } while (v);
    tmp[--i] = 'x';
    tmp[--i] = '0';
    put_str(m, tmp + i);
}

static const char* base_name(const char* path) {
    const char* b = path;
    for (const char* p = path; *p; p++) {
        if (*p == '/') { b = p + 1; }
    }
    return b;
}

static int has_substr(const char* hay, const char* needle) {
    size_t nl = cstr_len(needle);
    if (!nl) { return 1; }
    for (; *hay; hay++) {
        if (!strncmp(hay, needle, nl)) { return 1; }
    }
    return 0;
}

static uint64_t parse_u64(const char* s) {
    uint64_t v = 0;
    for (; *s >= '0' && *s <= '9'; s++) {
        v = v * 10 + (uint64_t)(*s - '0');
    }
    return v;
}

/* ---- library table ---- */

static unsigned lib_intern_locked(const char* name) {
    size_t n = atomic_load_explicit(&nlibs, memory_order_relaxed);
    for (size_t i = 0; i < n; i++) {
        if (!strcmp(libs[i].name, name)) { return (unsigned)i; }
    }
    if (n >= MAXLIBS) { return LIB_UNKNOWN; }
    size_t l = cstr_len(name);
    if (l >= BLASIUS_TA_NAME_LEN) { l = BLASIUS_TA_NAME_LEN - 1; }
    memcpy(libs[n].name, name, l);
    libs[n].name[l] = 0;
    libs[n].base = base_name(libs[n].name);
    atomic_store(&libs[n].fail_match, n != LIB_INTERNAL && has_substr(libs[n].base, fail_filter));
    atomic_store_explicit(&nlibs, n + 1, memory_order_release);
    return (unsigned)n;
}

static unsigned lib_intern(const char* name) {
    spin_lock(&lib_lock);
    unsigned i = lib_intern_locked(name);
    spin_unlock(&lib_lock);
    return i;
}

static void lib_table_init(void) {
    static atomic_flag done = ATOMIC_FLAG_INIT;
    if (atomic_flag_test_and_set(&done)) { return; }
    spin_lock(&lib_lock);
    lib_intern_locked("[internal]");
    lib_intern_locked("[unknown]");
    spin_unlock(&lib_lock);
}

static unsigned resolve(uintptr_t ra, const char** fname_out) {
    if (in_hook) { return LIB_INTERNAL; }
    size_t slot = (size_t)((ra >> 2) ^ (ra >> 14)) & (CACHE_SLOTS - 1);
    uint64_t e = atomic_load_explicit(&cache[slot], memory_order_relaxed);
    if (e && (e & ADDR_MASK) == (ra & ADDR_MASK) && !fname_out) { return (unsigned)(e >> 48); }
    in_hook = 1;
    lib_table_init();
    Dl_info di;
    const char* name = "[unknown]";
    if (dladdr((void*)ra, &di) && di.dli_fname && di.dli_fname[0]) { name = di.dli_fname; }
    unsigned idx = lib_intern(name);
    if (fname_out) { *fname_out = name; }
    atomic_store_explicit(&cache[slot], (ra & ADDR_MASK) | ((uint64_t)idx << 48), memory_order_relaxed);
    in_hook = 0;
    return idx;
}

/* ---- fatal errors ---- */

static void die(const char* what, const void* p, uintptr_t ra) {
    struct msg m = {.n = 0};
    const char* fname = "[unknown]";
    const char* sym = NULL;
    Dl_info di;
    in_hook = 1;
    if (dladdr((void*)ra, &di)) {
        if (di.dli_fname && di.dli_fname[0]) { fname = di.dli_fname; }
        sym = di.dli_sname;
    }
    put_str(&m, "BLASius test allocator: ");
    put_str(&m, what);
    put_str(&m, ": pointer ");
    put_hex(&m, (uintptr_t)p);
    put_str(&m, " released by library ");
    put_str(&m, fname);
    if (sym) {
        put_str(&m, " (in ");
        put_str(&m, sym);
        put_str(&m, ")");
    }
    put_str(&m, "\n");
    ssize_t r = write(2, m.buf, m.n);
    (void)r;
    abort();
}

/* ---- heap ---- */

static void arena_init_locked(void) {
    for (size_t sz = (size_t)1 << 36; sz >= ((size_t)1 << 28); sz >>= 1) {
        void* p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p != MAP_FAILED) {
            arena_base = p;
            arena_end = (char*)p + sz;
            arena_cur = p;
            return;
        }
    }
    arena_base = boot_arena;
    arena_end = boot_arena + sizeof boot_arena;
    arena_cur = boot_arena;
}

static unsigned class_of(size_t need) {
    unsigned c = MIN_CLASS;
    while (c < NCLASS && ((size_t)1 << c) < need) {
        c++;
    }
    return c;
}

static char* block_of(struct hdr* h) { return (char*)h + HDR - h->off; }
static void* user_of(struct hdr* h) { return (char*)h + HDR; }

static size_t capacity_of(struct hdr* h) { return (size_t)((block_of(h) + ((size_t)1 << h->cls)) - (char*)user_of(h)); }

/* align == 0: plain request (misalignment knob applies). */
static void* alloc_impl(size_t size, size_t align, unsigned lib) {
    unsigned mis = align ? 0 : atomic_load_explicit(&knob_misalign, memory_order_relaxed);
    size_t slack = align > 64 ? align : 0;
    if (size > ((size_t)1 << 46) || align > ((size_t)1 << 30)) {
        errno = ENOMEM;
        return NULL;
    }
    size_t need = size + HDR + mis + slack;
    unsigned c = class_of(need);
    if (c >= NCLASS) {
        errno = ENOMEM;
        return NULL;
    }
    spin_lock(&heap_lock);
    if (!arena_base) { arena_init_locked(); }
    struct hdr* reused = free_head[c];
    char* block;
    unsigned flags = 0;
    if (reused) {
        free_head[c] = reused->next;
        block = block_of(reused);
    } else {
        size_t sz = (size_t)1 << c;
        if ((size_t)(arena_end - arena_cur) < sz) {
            spin_unlock(&heap_lock);
            errno = ENOMEM;
            return NULL;
        }
        block = arena_cur;
        arena_cur += sz;
        flags = FLAG_FRESH;
    }
    spin_unlock(&heap_lock);

    char* user = block + HDR + mis;
    if (align > 64) { user = (char*)(((uintptr_t)user + align - 1) & ~(uintptr_t)(align - 1)); }
    struct hdr* h = (struct hdr*)(user - HDR);
    h->magic = MAGIC_LIVE ^ (uint64_t)(uintptr_t)h;
    h->req = size;
    h->next = NULL;
    h->cls = c;
    h->off = (uint32_t)(user - block);
    h->owner = lib;
    h->flags = flags;
    atomic_fetch_add_explicit(&libs[lib].lblocks, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&libs[lib].lbytes, size, memory_order_relaxed);
    return user;
}

static void count_alloc(unsigned lib, size_t size) {
    atomic_fetch_add_explicit(&libs[lib].allocs, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&libs[lib].abytes, size, memory_order_relaxed);
}

static int should_fail(unsigned lib) {
    uint64_t n = atomic_load_explicit(&fail_n, memory_order_relaxed);
    if (!n || !atomic_load_explicit(&libs[lib].fail_match, memory_order_relaxed)) { return 0; }
    uint64_t c = atomic_fetch_add(&fail_cnt, 1) + 1;
    if (c == n) {
        atomic_fetch_add(&fail_injected, 1);
        return 1;
    }
    return 0;
}

static struct hdr* validate(void* p, uintptr_t ra, const char* op) {
    char* c = p;
    if (c < arena_base || c >= arena_end || arena_base == NULL) { die("foreign free (pointer not from this allocator)", p, ra); }
    if ((uintptr_t)c < (uintptr_t)arena_base + HDR) { die("invalid free (not a block start)", p, ra); }
    struct hdr* h = (struct hdr*)(c - HDR);
    uint64_t x = (uint64_t)(uintptr_t)h;
    if (h->magic == (MAGIC_FREE ^ x)) { die("double free", p, ra); }
    if (h->magic != (MAGIC_LIVE ^ x)) { die("invalid free (not a block start)", p, ra); }
    (void)op;
    return h;
}

static void release(struct hdr* h, unsigned lib) {
    atomic_fetch_add_explicit(&libs[lib].frees, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&libs[lib].fbytes, h->req, memory_order_relaxed);
    if (h->owner != lib) { atomic_fetch_add_explicit(&libs[lib].xfrees, 1, memory_order_relaxed); }
    atomic_fetch_sub_explicit(&libs[h->owner].lblocks, 1, memory_order_relaxed);
    atomic_fetch_sub_explicit(&libs[h->owner].lbytes, h->req, memory_order_relaxed);
    if (atomic_load_explicit(&knob_poison, memory_order_relaxed)) { memset(user_of(h), POISON_BYTE, h->req); }
    h->magic = MAGIC_FREE ^ (uint64_t)(uintptr_t)h;
    h->flags &= ~FLAG_FRESH;
    spin_lock(&heap_lock);
    h->next = free_head[h->cls];
    free_head[h->cls] = h;
    spin_unlock(&heap_lock);
}

/* Shared tail of every allocating entry point. */
static void* do_alloc(size_t size, size_t align, uintptr_t ra) {
    unsigned lib = resolve(ra, NULL);
    if (should_fail(lib)) {
        errno = ENOMEM;
        return NULL;
    }
    void* p = alloc_impl(size, align, lib);
    if (p) { count_alloc(lib, size); }
    return p;
}

static int is_pow2(size_t v) { return v && !(v & (v - 1)); }

/* ---- public entry points ---- */

EXPORT void* malloc(size_t size) { return do_alloc(size, 0, (uintptr_t)__builtin_return_address(0)); }

EXPORT void free(void* p) {
    if (!p) { return; }
    uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    unsigned lib = resolve(ra, NULL);
    release(validate(p, ra, "free"), lib);
}

EXPORT void* calloc(size_t n, size_t sz) {
    size_t total;
    if (__builtin_mul_overflow(n, sz, &total)) {
        errno = ENOMEM;
        return NULL;
    }
    void* p = do_alloc(total, 0, (uintptr_t)__builtin_return_address(0));
    if (p) {
        struct hdr* h = (struct hdr*)((char*)p - HDR);
        if (!(h->flags & FLAG_FRESH)) { memset(p, 0, total); }
    }
    return p;
}

EXPORT void* realloc(void* p, size_t size) {
    uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    if (!p) { return do_alloc(size, 0, ra); }
    unsigned lib = resolve(ra, NULL);
    struct hdr* old = validate(p, ra, "realloc");
    if (size == 0) {
        release(old, lib);
        return NULL;
    }
    if (should_fail(lib)) {
        errno = ENOMEM;
        return NULL;
    }
    void* np = alloc_impl(size, 0, lib);
    if (!np) { return NULL; }
    count_alloc(lib, size);
    memcpy(np, p, old->req < size ? old->req : size);
    release(old, lib);
    return np;
}

EXPORT void* reallocarray(void* p, size_t n, size_t sz) {
    size_t total;
    if (__builtin_mul_overflow(n, sz, &total)) {
        errno = ENOMEM;
        return NULL;
    }
    return realloc(p, total);
}

EXPORT int posix_memalign(void** out, size_t align, size_t size) {
    if (align < sizeof(void*) || !is_pow2(align)) { return EINVAL; }
    int saved = errno;
    void* p = do_alloc(size, align, (uintptr_t)__builtin_return_address(0));
    if (!p) {
        int e = errno;
        errno = saved;
        return e;
    }
    *out = p;
    return 0;
}

EXPORT void* aligned_alloc(size_t align, size_t size) {
    if (!is_pow2(align)) {
        errno = EINVAL;
        return NULL;
    }
    return do_alloc(size, align, (uintptr_t)__builtin_return_address(0));
}

EXPORT void* memalign(size_t align, size_t size) {
    size_t a = 1;
    while (a < align && a) {
        a <<= 1;
    }
    return do_alloc(size, a, (uintptr_t)__builtin_return_address(0));
}

EXPORT void* valloc(size_t size) { return do_alloc(size, (size_t)sysconf(_SC_PAGESIZE), (uintptr_t)__builtin_return_address(0)); }

EXPORT void* pvalloc(size_t size) {
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    if (size > SIZE_MAX - page) {
        errno = ENOMEM;
        return NULL;
    }
    return do_alloc((size + page - 1) & ~(page - 1), page, (uintptr_t)__builtin_return_address(0));
}

EXPORT size_t malloc_usable_size(void* p) {
    if (!p) { return 0; }
    return capacity_of(validate(p, (uintptr_t)__builtin_return_address(0), "malloc_usable_size"));
}

/* ---- control API ---- */

static void copy_stats(size_t i, blasius_ta_libstats* out) {
    struct lib* l = &libs[i];
    memcpy(out->name, l->name, sizeof out->name);
    out->allocs = atomic_load(&l->allocs);
    out->frees = atomic_load(&l->frees);
    out->alloc_bytes = atomic_load(&l->abytes);
    out->free_bytes = atomic_load(&l->fbytes);
    out->cross_frees = atomic_load(&l->xfrees);
    out->live_blocks = atomic_load(&l->lblocks);
    out->live_bytes = atomic_load(&l->lbytes);
}

EXPORT size_t blasius_ta_nlibs(void) {
    lib_table_init();
    return atomic_load_explicit(&nlibs, memory_order_acquire);
}

EXPORT int blasius_ta_lib(size_t i, blasius_ta_libstats* out) {
    if (i >= blasius_ta_nlibs()) { return -1; }
    copy_stats(i, out);
    return 0;
}

EXPORT int blasius_ta_find(const char* substr, blasius_ta_libstats* out) {
    size_t n = blasius_ta_nlibs();
    for (size_t i = 2; i < n; i++) {
        if (has_substr(libs[i].base, substr)) {
            copy_stats(i, out);
            return 0;
        }
    }
    return -1;
}

EXPORT void blasius_ta_reset(void) {
    size_t n = blasius_ta_nlibs();
    for (size_t i = 0; i < n; i++) {
        atomic_store(&libs[i].allocs, 0);
        atomic_store(&libs[i].frees, 0);
        atomic_store(&libs[i].abytes, 0);
        atomic_store(&libs[i].fbytes, 0);
        atomic_store(&libs[i].xfrees, 0);
    }
}

EXPORT void blasius_ta_fail_nth(uint64_t n, const char* lib_substr) {
    lib_table_init();
    spin_lock(&lib_lock);
    size_t l = lib_substr ? cstr_len(lib_substr) : 0;
    if (l >= sizeof fail_filter) { l = sizeof fail_filter - 1; }
    memcpy(fail_filter, lib_substr ? lib_substr : "", l);
    fail_filter[l] = 0;
    size_t cnt = atomic_load(&nlibs);
    for (size_t i = 0; i < cnt; i++) {
        atomic_store(&libs[i].fail_match, i != LIB_INTERNAL && has_substr(libs[i].base, fail_filter));
    }
    atomic_store(&fail_cnt, 0);
    atomic_store(&fail_n, n);
    spin_unlock(&lib_lock);
}

EXPORT uint64_t blasius_ta_failures(void) { return atomic_load(&fail_injected); }

/* ---- fork safety and configuration ---- */

static void atfork_prepare(void) { spin_lock(&heap_lock); }
static void atfork_release(void) { spin_unlock(&heap_lock); }

__attribute__((constructor(101))) static void ta_init(void) {
    lib_table_init();
    const char* v = getenv("BLASIUS_TA_MISALIGN");
    if (v) {
        uint64_t k = parse_u64(v);
        if (k < 64 && k % 16 == 0) { atomic_store(&knob_misalign, (unsigned)k); }
    }
    v = getenv("BLASIUS_TA_POISON");
    if (v && *v && *v != '0') { atomic_store(&knob_poison, 1); }
    v = getenv("BLASIUS_TA_FAIL_NTH");
    if (v) { blasius_ta_fail_nth(parse_u64(v), getenv("BLASIUS_TA_FAIL_LIB")); }
    pthread_atfork(atfork_prepare, atfork_release, atfork_release);
}
