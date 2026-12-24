/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file rebind.h
 * @brief Test oracle only: BLASius's own rebinding prototype from the
 *        rebinding-gates study (docs/findings/rebinding-gates.md).
 *
 * The prototype's code, reformatted to the project style. Not
 * built into the library: the tests compare the module's rewrites with this
 * walker's (prototype_oracle.c).
 */
/* Targeted rebinding prototype.
 *
 * After a plain RTLD_NOW | RTLD_LOCAL load, repoint every symbolic relocation
 * in the objects this load brought in that resolved outside those objects,
 * when those objects themselves define the name. Covers JUMP_SLOT, GLOB_DAT
 * and ABS64 (function-pointer tables), functions and data. Unresolved lazy
 * slots (objects the provider dlopened itself, e.g. MKL's layers) are included.
 * TLS is reported, never touched. Prototype quality: lookups are uncached
 * dlsym/dladdr calls, which is why load costs reach seconds for MKL.
 */
#ifndef REBIND_H
#define REBIND_H
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#if defined(__x86_64__)
#define R_SLOT R_X86_64_JUMP_SLOT
#define R_GLOB R_X86_64_GLOB_DAT
#define R_ABS  R_X86_64_64
#define R_TLS1 R_X86_64_TPOFF64
#define R_TLS2 R_X86_64_DTPMOD64
#define R_TLS3 R_X86_64_TLSDESC
#elif defined(__aarch64__)
#define R_SLOT R_AARCH64_JUMP_SLOT
#define R_GLOB R_AARCH64_GLOB_DAT
#define R_ABS  R_AARCH64_ABS64
#define R_TLS1 R_AARCH64_TLS_TPREL
#define R_TLS2 R_AARCH64_TLS_DTPMOD
#define R_TLS3 R_AARCH64_TLSDESC
#else
#error unsupported
#endif

#define RB_MAXOBJ 128
typedef struct {
    int objects, relocs, outside, rebound_fn, rebound_data, remaining, tls_outside;
    int alloc_slots, alloc_mismatch;
    double ms;
} rb_stats;

static struct link_map* rb_snap[1024];
static int rb_nsnap;

static void rb_snapshot(void) {
    rb_nsnap = 0;
    void* self = dlopen(NULL, RTLD_LAZY);
    struct link_map* l;
    dlinfo(self, RTLD_DI_LINKMAP, &l);
    while (l->l_prev) {
        l = l->l_prev;
    }
    for (; l && rb_nsnap < 1024; l = l->l_next) {
        rb_snap[rb_nsnap++] = l;
    }
}
static int rb_known(struct link_map* m) {
    for (int i = 0; i < rb_nsnap; i++) {
        if (rb_snap[i] == m) { return 1; }
    }
    return 0;
}
/* The C runtime and OpenMP runtimes are shared by design, never owned. */
static int rb_system(const char* n) {
    const char* b = strrchr(n, '/');
    b = b ? b + 1 : n;
    static const char* x[] = {"libc.so", "libm.so", "libpthread.so", "libdl.so",   "librt.so", "ld-linux",  "libgcc_s.so", "libstdc++.so",
                              "libgomp", "libomp",  "libiomp5",      "linux-vdso", "libmvec",  "libatomic", NULL};
    if (!*b) { return 1; }
    /* PROTOTYPE switch: an OpenMP runtime the provider's own load brought in counts as owned */
    static int own_omp = -1;
    if (own_omp < 0) { own_omp = getenv("RF_OWN_OMP") != NULL; }
    if (own_omp && (!strncmp(b, "libgomp", 7) || !strncmp(b, "libomp", 6) || !strncmp(b, "libiomp5", 8))) { return 0; }
    for (int i = 0; x[i]; i++) {
        if (!strncmp(b, x[i], strlen(x[i]))) { return 1; }
    }
    return 0;
}

typedef struct {
    ElfW(Addr) lo, hi;
} rb_range;
static rb_range rb_ranges[RB_MAXOBJ * 6];
static int rb_nranges;
static struct link_map* rb_own[RB_MAXOBJ];
static void* rb_handle[RB_MAXOBJ];
static int rb_nown;

static int rb_ranges_cb(struct dl_phdr_info* i, size_t z, void* d) {
    (void)z;
    (void)d;
    for (int q = 0; q < rb_nown; q++) {
        if (rb_own[q]->l_addr == i->dlpi_addr) {
            for (int k = 0; k < i->dlpi_phnum; k++) {
                if (i->dlpi_phdr[k].p_type == PT_LOAD && rb_nranges < RB_MAXOBJ * 6) {
                    rb_ranges[rb_nranges].lo = i->dlpi_addr + i->dlpi_phdr[k].p_vaddr;
                    rb_ranges[rb_nranges].hi = rb_ranges[rb_nranges].lo + i->dlpi_phdr[k].p_memsz;
                    rb_nranges++;
                }
            }
        }
    }
    return 0;
}
static int rb_inside(ElfW(Addr) p) {
    for (int i = 0; i < rb_nranges; i++) {
        if (p >= rb_ranges[i].lo && p < rb_ranges[i].hi) { return 1; }
    }
    return 0;
}

typedef struct {
    struct link_map* m;
    ElfW(Addr) a;
    size_t s;
} rb_relro;
static int rb_relro_cb(struct dl_phdr_info* i, size_t z, void* d) {
    (void)z;
    rb_relro* c = d;
    if (i->dlpi_addr != c->m->l_addr) { return 0; }
    for (int k = 0; k < i->dlpi_phnum; k++) {
        if (i->dlpi_phdr[k].p_type == PT_GNU_RELRO) {
            c->a = i->dlpi_addr + i->dlpi_phdr[k].p_vaddr;
            c->s = i->dlpi_phdr[k].p_memsz;
        }
    }
    return 1;
}

static int rb_same(struct link_map* m, ElfW(Addr) p) {
    Dl_info i;
    return dladdr((void*)p, &i) && (ElfW(Addr))i.dli_fbase == m->l_addr;
}

/* write=0 only measures, so a verify pass can follow the rewrite. */
static void rb_walk(void* h, rb_stats* st, int write, int verbose) {
    long pg = sysconf(_SC_PAGESIZE);
    void* host_malloc = dlsym(RTLD_DEFAULT, "malloc");
    void* host_free = dlsym(RTLD_DEFAULT, "free");
    for (int i = 0; i < rb_nown; i++) {
        struct link_map* m = rb_own[i];
        ElfW(Sym)* sym = 0;
        const char* str = 0;
        ElfW(Rela)* jr = 0, *ra = 0;
        size_t js = 0, rs = 0;
        for (ElfW(Dyn)* d = m->l_ld; d->d_tag; d++) {
            switch (d->d_tag) {
                case DT_SYMTAB: sym = (void*)d->d_un.d_ptr; break;
                case DT_STRTAB: str = (void*)d->d_un.d_ptr; break;
                case DT_JMPREL: jr = (void*)d->d_un.d_ptr; break;
                case DT_PLTRELSZ: js = d->d_un.d_val; break;
                case DT_RELA: ra = (void*)d->d_un.d_ptr; break;
                case DT_RELASZ: rs = d->d_un.d_val; break;
            }
        }
        if (!sym || !str) { continue; }
        rb_relro rr = {m, 0, 0};
        dl_iterate_phdr(rb_relro_cb, &rr);
        ElfW(Addr) base = rr.a & ~(ElfW(Addr))(pg - 1);
        if (write && rr.s) { mprotect((void*)base, rr.a + rr.s - base, PROT_READ | PROT_WRITE); }
        for (int t = 0; t < 2; t++) {
            ElfW(Rela)* r = t ? ra : jr;
            size_t n = (t ? rs : js) / sizeof(ElfW(Rela));
            for (size_t k = 0; k < n; k++) {
                unsigned ty = ELF64_R_TYPE(r[k].r_info);
                unsigned si = ELF64_R_SYM(r[k].r_info);
                if (!si) { continue; }
                const char* nm = str + sym[si].st_name;
                if (!*nm) { continue; }
                if (ty == R_TLS1 || ty == R_TLS2 || ty == R_TLS3) {
                    if (!write && dlsym(h, nm) && sym[si].st_shndx == SHN_UNDEF) { st->tls_outside++; }
                    continue;
                }
                if (ty != R_SLOT && ty != R_GLOB && ty != R_ABS) { continue; }
                st->relocs += write;
                ElfW(Addr)* slot = (ElfW(Addr)*)(m->l_addr + r[k].r_offset);
                ElfW(Addr) add = ty == R_ABS ? (ElfW(Addr))r[k].r_addend : 0;
                ElfW(Addr) cur = *slot;
                if (!write && (!strcmp(nm, "malloc") || !strcmp(nm, "free"))) {
                    st->alloc_slots++;
                    void* want = nm[0] == 'm' ? host_malloc : host_free;
                    if ((void*)cur != want) { st->alloc_mismatch++; }
                }
                /* An unresolved lazy slot points at its own PLT: it looks inside but will
                 * resolve global-first later. Only objects opened lazily by the provider
                 * itself have these, since the harness opens with RTLD_NOW. */
                int own_range = ty == R_SLOT && rb_inside(cur) && rb_same(m, cur);
                if (rb_inside(cur - add) && !own_range) { continue; }
                if (write) { st->outside++; }
                /* look the name up across every owned object, not only the handle's tree */
                void* def = 0;
                Dl_info inf;
                ElfW(Sym)* ds = 0;
                unsigned stt = 0;
                for (int q = -1; q < rb_nown && !def; q++) {
                    void* hh = q < 0 ? h : rb_handle[q];
                    if (!hh) { continue; }
                    void* d2 = dlsym(hh, nm);
                    if (!d2 || !rb_inside((ElfW(Addr))d2)) { continue; }
                    if (!dladdr1(d2, &inf, (void**)&ds, RTLD_DL_SYMENT) || !ds) { continue; }
                    stt = ELF64_ST_TYPE(ds->st_info);
                    def = d2;
                }
                if (!def || stt == STT_TLS) { continue; }
                if (*slot == (ElfW(Addr))def + add) { continue; }
                if (!write) {
                    st->remaining++;
                    continue;
                }
                *slot = (ElfW(Addr))def + add;
                if (stt == STT_FUNC || stt == STT_GNU_IFUNC) {
                    st->rebound_fn++;
                } else {
                    st->rebound_data++;
                }
                if (verbose) { fprintf(stderr, "    rebound %s\n", nm); }
            }
        }
        if (write && rr.s) { mprotect((void*)base, rr.a + rr.s - base, PROT_READ); }
    }
}

/* Own = everything the load brought in beyond the snapshot, minus the runtime. */
static void rb_collect(void* h) {
    struct link_map* first;
    dlinfo(h, RTLD_DI_LINKMAP, &first);
    while (first->l_prev) {
        first = first->l_prev;
    }
    rb_nown = 0;
    for (struct link_map* l = first; l; l = l->l_next) {
        if (!rb_known(l) && !rb_system(l->l_name) && rb_nown < RB_MAXOBJ) { rb_own[rb_nown++] = l; }
    }
    for (int q = 0; q < rb_nown; q++) {
        rb_handle[q] = dlopen(rb_own[q]->l_name, RTLD_LAZY | RTLD_NOLOAD);
    }
    rb_nranges = 0;
    dl_iterate_phdr(rb_ranges_cb, NULL);
}

static void rb_apply(void* h, rb_stats* st, int verbose) {
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    rb_collect(h);
    st->objects = rb_nown;
    rb_walk(h, st, 1, verbose);
    clock_gettime(CLOCK_MONOTONIC, &b);
    st->ms = (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) * 1e-6;
}
/* Report only: what is still bound outside, and do allocator slots match the host. */
static void rb_verify(void* h, rb_stats* st) {
    rb_collect(h);
    if (!st->objects) { st->objects = rb_nown; }
    rb_walk(h, st, 0, 0);
}
#endif
