/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file rebind_fast.h
 * @brief Test oracle only: BLASius's own rebinding prototype from the
 *        rebinding-gates study (docs/findings/rebinding-gates.md).
 *
 * The prototype's code, reformatted to the project style. Not
 * built into the library: the tests compare the module's rewrites with this
 * walker's (prototype_oracle.c).
 */
/* PROTOTYPE: targeted rebinding with one symbol-hash lookup per (relocation, owned object).
 *
 * Same decision rule as rb_walk in rebind.h, which stays as the reference and the verifier:
 * repoint a JUMP_SLOT / GLOB_DAT / ABS64 entry in an owned object when it resolves outside the
 * owned objects (or is an unresolved lazy slot into its own PLT) and an owned object defines the
 * name. What changes is how "defines the name" and "inside" are answered:
 *   - the definition comes from each owned object's own DT_GNU_HASH (or DT_HASH) table, read in
 *     place: no dlsym over the handle's scope and no dladdr1 linear scan per relocation;
 *   - "inside" is a binary search over the owned objects' sorted load spans.
 * STT_GNU_IFUNC definitions go through dlsym on that object, so the resolver runs once.
 * Not handled (counted, never guessed): symbol-version requirements on the relocation; a
 * definition whose only version is hidden (non-default) is skipped, matching dlsym.
 */
#ifndef REBIND_FAST_H
#define REBIND_FAST_H
#include "rebind.h"

typedef struct {
    struct link_map* m;
    void* handle;
    const ElfW(Sym) * sym;
    const char* str;
    const ElfW(Half) * versym;
    /* DT_GNU_HASH */
    uint32_t nbuckets, symoffset, bloom_size, bloom_shift;
    const ElfW(Addr) * bloom;
    const uint32_t *buckets, *chain;
    /* DT_HASH fallback */
    const uint32_t* sysv;
    ElfW(Addr) lo, hi;
} rf_obj;

static rf_obj rf_objs[RB_MAXOBJ];
static int rf_n;
static int rf_order[RB_MAXOBJ];                                         /* lookup order: the handle's object first, then link-map order */
static int rf_sorted[RB_MAXOBJ];                                        /* by lo, for the inside test */
static int rf_ifunc, rf_hidden_skips, rf_weak_fn, rf_weak_data, rf_cxx; /* weak = owned definition is STB_WEAK/UNIQUE; cxx = _Z name */

static uint32_t rf_gnu_hash(const char* s) {
    uint32_t h = 5381;
    for (; *s; s++) {
        h = h * 33 + (unsigned char)*s;
    }
    return h;
}
static uint32_t rf_sysv_hash(const char* s) {
    uint32_t h = 0, g;
    for (; *s; s++) {
        h = (h << 4) + (unsigned char)*s;
        if ((g = h & 0xf0000000)) { h ^= g >> 24; }
        h &= ~g;
    }
    return h;
}

static int rf_defined(const rf_obj* o, uint32_t i) {
    const ElfW(Sym)* s = &o->sym[i];
    unsigned b = ELF64_ST_BIND(s->st_info), t = ELF64_ST_TYPE(s->st_info);
    if (s->st_shndx == SHN_UNDEF || (!s->st_value && t != STT_TLS)) { return 0; }
    if (b != STB_GLOBAL && b != STB_WEAK && b != STB_GNU_UNIQUE) { return 0; }
    if (ELF64_ST_VISIBILITY(s->st_other) == STV_HIDDEN || ELF64_ST_VISIBILITY(s->st_other) == STV_INTERNAL) { return 0; }
    if (o->versym && (o->versym[i] & 0x8000)) {
        rf_hidden_skips++;
        return 0;
    }
    return 1;
}

static const ElfW(Sym) * rf_lookup(const rf_obj* o, const char* nm, uint32_t gh, uint32_t sh) {
    if (o->buckets) {
        ElfW(Addr) w = o->bloom[(gh / (8 * sizeof(ElfW(Addr)))) & (o->bloom_size - 1)];
        unsigned b1 = gh % (8 * sizeof(ElfW(Addr))), b2 = (gh >> o->bloom_shift) % (8 * sizeof(ElfW(Addr)));
        if (!((w >> b1) & (w >> b2) & 1)) { return 0; }
        uint32_t i = o->buckets[gh % o->nbuckets];
        if (i < o->symoffset) { return 0; }
        for (;; i++) {
            uint32_t h2 = o->chain[i - o->symoffset];
            if ((h2 | 1) == (gh | 1) && !strcmp(nm, o->str + o->sym[i].st_name) && rf_defined(o, i)) { return &o->sym[i]; }
            if (h2 & 1) { return 0; }
        }
    }
    if (o->sysv) {
        uint32_t nb = o->sysv[0];
        const uint32_t *bucket = o->sysv + 2, *chain = bucket + nb;
        for (uint32_t i = bucket[sh % nb]; i; i = chain[i]) {
            if (!strcmp(nm, o->str + o->sym[i].st_name) && rf_defined(o, i)) { return &o->sym[i]; }
        }
    }
    return 0;
}

static int rf_find(ElfW(Addr) p) { /* index into rf_objs of the owned object holding p, or -1 */
    int lo = 0, hi = rf_n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        const rf_obj* o = &rf_objs[rf_sorted[mid]];
        if (p < o->lo) {
            hi = mid - 1;
        } else if (p >= o->hi) {
            lo = mid + 1;
        } else {
            return rf_sorted[mid];
        }
    }
    return -1;
}

static int rf_span_cb(struct dl_phdr_info* i, size_t z, void* d) {
    (void)z;
    (void)d;
    for (int q = 0; q < rf_n; q++) {
        rf_obj* o = &rf_objs[q];
        if (o->m->l_addr != i->dlpi_addr || o->hi) { continue; }
        o->lo = ~(ElfW(Addr))0;
        for (int k = 0; k < i->dlpi_phnum; k++) {
            if (i->dlpi_phdr[k].p_type == PT_LOAD) {
                ElfW(Addr) a = i->dlpi_addr + i->dlpi_phdr[k].p_vaddr, b = a + i->dlpi_phdr[k].p_memsz;
                if (a < o->lo) { o->lo = a; }
                if (b > o->hi) { o->hi = b; }
            }
        }
        break;
    }
    return 0;
}

static void rf_collect(void* h) {
    rb_collect(h); /* same owned set as the reference: beyond the snapshot, minus the runtime */
    struct link_map* hm;
    dlinfo(h, RTLD_DI_LINKMAP, &hm);
    rf_n = rb_nown;
    int first = -1;
    for (int q = 0; q < rf_n; q++) {
        rf_obj* o = &rf_objs[q];
        memset(o, 0, sizeof *o);
        o->m = rb_own[q];
        o->handle = rb_handle[q];
        if (o->m == hm) { first = q; }
        for (ElfW(Dyn)* d = o->m->l_ld; d->d_tag; d++) {
            switch (d->d_tag) {
                case DT_SYMTAB: o->sym = (void*)d->d_un.d_ptr; break;
                case DT_STRTAB: o->str = (void*)d->d_un.d_ptr; break;
                case DT_VERSYM: o->versym = (void*)d->d_un.d_ptr; break;
                case DT_HASH: o->sysv = (void*)d->d_un.d_ptr; break;
                case DT_GNU_HASH: {
                    const uint32_t* g = (void*)d->d_un.d_ptr;
                    o->nbuckets = g[0];
                    o->symoffset = g[1];
                    o->bloom_size = g[2];
                    o->bloom_shift = g[3];
                    o->bloom = (const ElfW(Addr)*)(g + 4);
                    o->buckets = (const uint32_t*)(o->bloom + o->bloom_size);
                    o->chain = o->buckets + o->nbuckets;
                    break;
                }
            }
        }
    }
    int k = 0;
    if (first >= 0) { rf_order[k++] = first; }
    for (int q = 0; q < rf_n; q++) {
        if (q != first) { rf_order[k++] = q; }
    }
    dl_iterate_phdr(rf_span_cb, NULL);
    for (int q = 0; q < rf_n; q++) {
        rf_sorted[q] = q;
    }
    for (int a = 1; a < rf_n; a++) { /* insertion sort, rf_n is small */
        for (int b = a; b > 0 && rf_objs[rf_sorted[b]].lo < rf_objs[rf_sorted[b - 1]].lo; b--) {
            int t = rf_sorted[b];
            rf_sorted[b] = rf_sorted[b - 1];
            rf_sorted[b - 1] = t;
        }
    }
}

static void rf_walk(rb_stats* st, int verbose, int write) {
    long pg = sysconf(_SC_PAGESIZE);
    for (int i = 0; i < rf_n; i++) {
        rf_obj* me = &rf_objs[i];
        struct link_map* m = me->m;
        ElfW(Rela)* jr = 0, *ra = 0;
        size_t js = 0, rs = 0;
        for (ElfW(Dyn)* d = m->l_ld; d->d_tag; d++) {
            switch (d->d_tag) {
                case DT_JMPREL: jr = (void*)d->d_un.d_ptr; break;
                case DT_PLTRELSZ: js = d->d_un.d_val; break;
                case DT_RELA: ra = (void*)d->d_un.d_ptr; break;
                case DT_RELASZ: rs = d->d_un.d_val; break;
            }
        }
        if (!me->sym || !me->str) { continue; }
        rb_relro rr = {m, 0, 0};
        dl_iterate_phdr(rb_relro_cb, &rr);
        ElfW(Addr) base = rr.a & ~(ElfW(Addr))(pg - 1);
        int opened = 0;
        for (int t = 0; t < 2; t++) {
            ElfW(Rela)* r = t ? ra : jr;
            size_t n = (t ? rs : js) / sizeof(ElfW(Rela));
            for (size_t k = 0; k < n; k++) {
                unsigned ty = ELF64_R_TYPE(r[k].r_info), si = ELF64_R_SYM(r[k].r_info);
                if (!si || (ty != R_SLOT && ty != R_GLOB && ty != R_ABS)) { continue; }
                st->relocs++;
                ElfW(Addr)* slot = (ElfW(Addr)*)(m->l_addr + r[k].r_offset);
                ElfW(Addr) add = ty == R_ABS ? (ElfW(Addr))r[k].r_addend : 0, cur = *slot;
                int at = rf_find(cur - add);
                int own_plt = ty == R_SLOT && at == i;
                if (at >= 0 && !own_plt) { continue; }
                const char* nm = me->str + me->sym[si].st_name;
                if (!*nm) { continue; }
                st->outside++;
                uint32_t gh = rf_gnu_hash(nm), sh = 0;
                int sh_done = 0;
                const ElfW(Sym)* ds = 0;
                const rf_obj* dobj = 0;
                for (int q = 0; q < rf_n && !ds; q++) {
                    const rf_obj* o = &rf_objs[rf_order[q]];
                    if (!o->buckets && o->sysv && !sh_done) {
                        sh = rf_sysv_hash(nm);
                        sh_done = 1;
                    }
                    if ((ds = rf_lookup(o, nm, gh, sh))) { dobj = o; }
                }
                if (!ds) { continue; }
                unsigned stt = ELF64_ST_TYPE(ds->st_info);
                if (stt == STT_TLS) { continue; }
                /* candidate rule: weak / vague-linkage owned definitions keep normal (global-first) resolution */
                static int skip_weak = -1;
                if (skip_weak < 0) { skip_weak = getenv("RF_SKIP_WEAK") != NULL; }
                if (skip_weak && ELF64_ST_BIND(ds->st_info) != STB_GLOBAL) { continue; }
                ElfW(Addr) def = dobj->m->l_addr + ds->st_value;
                if (stt == STT_GNU_IFUNC) {
                    rf_ifunc++;
                    def = (ElfW(Addr))dlsym(dobj->handle, nm);
                    if (!def) { continue; }
                }
                if (*slot == def + add) { continue; }
                if (!write) {
                    st->remaining++;
                    if (verbose) { fprintf(stderr, "    would rebind %s in %s\n", nm, m->l_name); }
                    continue;
                }
                if (!opened && rr.s) {
                    mprotect((void*)base, rr.a + rr.s - base, PROT_READ | PROT_WRITE);
                    opened = 1;
                }
                *slot = def + add;
                if (stt == STT_FUNC || stt == STT_GNU_IFUNC) {
                    st->rebound_fn++;
                } else {
                    st->rebound_data++;
                }
                if (ELF64_ST_BIND(ds->st_info) != STB_GLOBAL) {
                    if (stt == STT_FUNC || stt == STT_GNU_IFUNC) {
                        rf_weak_fn++;
                    } else {
                        rf_weak_data++;
                    }
                }
                if (nm[0] == '_' && nm[1] == 'Z') { rf_cxx++; }
                if (verbose) { fprintf(stderr, "    rebound %s\n", nm); }
            }
        }
        if (opened) { mprotect((void*)base, rr.a + rr.s - base, PROT_READ); }
    }
}

/* Times the whole step a Swap prepare would pay: collecting the owned set plus the walk. */
static void rf_apply(void* h, rb_stats* st, int verbose) {
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    rf_collect(h);
    st->objects = rf_n;
    rf_walk(st, verbose, 1);
    clock_gettime(CLOCK_MONOTONIC, &b);
    st->ms = (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) * 1e-6;
}
/* Dry run over everything owned now: what is still bound outside (e.g. layers loaded after priming). */
static void rf_verify(void* h, rb_stats* st, int verbose) {
    rf_collect(h);
    st->objects = rf_n;
    rf_walk(st, verbose, 0);
}
#endif
