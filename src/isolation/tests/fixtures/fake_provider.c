// SPDX-License-Identifier: Apache-2.0
/**
 * @file fake_provider.c
 * @brief A fake provider whose internal references the global intruder captures.
 *
 * Its own definitions report tag 1; the intruder's report 2; fake_core's 3.
 * Built -fPIC -fsemantic-interposition and linked -z relro -z now, so every
 * reference below goes through a JUMP_SLOT, GLOB_DAT or ABS64 relocation and
 * the GOT and the pointer tables sit in RELRO.
 */

/** @brief Exported and never inlined, so every call below really goes through a relocation. */
#define FAKE_API __attribute__((visibility("default"), noinline))

extern FAKE_API int fake_kernel(void) { return 1; }
extern int fake_data;
int fake_data = 1;

// Weak owned definitions: rebound too.
extern __attribute__((weak)) FAKE_API int fake_weak_fn(void) { return 1; }
extern int fake_weak_data;
__attribute__((weak)) int fake_weak_data = 1;

// An IFUNC definition: rebinding resolves it through dlsym.
static int fake_ifunc_impl(void) { return 1; }
static int (*resolve_fake_ifunc(void))(void) { return fake_ifunc_impl; }
int fake_ifunc(void) __attribute__((ifunc("resolve_fake_ifunc")));

// TLS: never rebound, so &fake_tls stays the intruder's.
__thread int fake_tls = 1;

extern int fake_core_kernel(void);

// ABS64 relocations in .data.rel.ro (RELRO): a function and a data pointer.
extern int (*const fake_fn_table[])(void);
int (*const fake_fn_table[])(void) = {fake_kernel, fake_weak_fn};
extern int* const fake_data_table[];
int* const fake_data_table[] = {&fake_data, &fake_weak_data};

typedef int (*fake_fn)(void);

extern FAKE_API int fake_call_kernel(void) { return fake_kernel(); }
extern FAKE_API int fake_call_core(void) { return fake_core_kernel(); }
extern FAKE_API int fake_call_weak(void) { return fake_weak_fn(); }
extern FAKE_API int fake_call_ifunc(void) { return fake_ifunc(); }
extern FAKE_API int fake_read_data(void) { return fake_data; }
extern FAKE_API int fake_read_weak_data(void) { return fake_weak_data; }
extern FAKE_API int fake_call_table(int i) {
    const fake_fn* volatile table = fake_fn_table;
    return table[i]();
}
extern FAKE_API int fake_read_table(int i) {
    int* const* volatile table = fake_data_table;
    return *table[i];
}
extern FAKE_API int* fake_tls_address(void) { return &fake_tls; }
