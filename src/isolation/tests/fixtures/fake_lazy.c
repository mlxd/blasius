// SPDX-License-Identifier: Apache-2.0
/**
 * @file fake_lazy.c
 * @brief Linked -z lazy and opened RTLD_LAZY, like the layers MKL opens itself: its JUMP_SLOT still
 *        points at its own PLT, unresolved, and would bind to the intruder on first call.
 *
 * Rebinding resolves it eagerly to the own definition.
 */
// NOLINTBEGIN(misc-use-internal-linkage): a fixture shared library: these functions are its exported ABI

__attribute__((visibility("default"), noinline)) int fake_lazy_kernel(void) { return 1; }
__attribute__((visibility("default"), noinline)) int fake_call_lazy(void) { return fake_lazy_kernel(); }
// NOLINTEND(misc-use-internal-linkage)
