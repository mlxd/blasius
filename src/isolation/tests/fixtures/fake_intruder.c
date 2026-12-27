// SPDX-License-Identifier: Apache-2.0
/**
 * @file fake_intruder.c
 * @brief The global intruder: loaded RTLD_GLOBAL before any fake provider, it defines every name
 *        the providers use internally, so their RTLD_LOCAL references bind here first (capture).
 *
 * Every definition reports tag 2.
 */

extern int fake_kernel(void) { return 2; }
extern int fake_core_kernel(void) { return 2; }
extern int fake_weak_fn(void) { return 2; }
extern int fake_ifunc(void) { return 2; }
extern int fake_lazy_kernel(void) { return 2; }
extern int fake_hidden(void) { return 2; }

extern int fake_data;
int fake_data = 2;
extern int fake_weak_data;
int fake_weak_data = 2;

__thread int fake_tls = 2;
extern int* fake_intruder_tls_address(void) { return &fake_tls; }
