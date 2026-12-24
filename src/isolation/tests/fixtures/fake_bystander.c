// SPDX-License-Identifier: Apache-2.0
/**
 * @file fake_bystander.c
 * @brief A Consumer's own library, unrelated to any provider: loaded while a provider is opened, it
 *        stands in for another thread's dlopen in the prepare window.
 *
 * Built twice: once beside the fake providers and once in another directory, so a test can tell the
 * owned set's two rules apart (a layer named by the preset, or a new object in the provider's own
 * directory).
 */
// NOLINTBEGIN(misc-use-internal-linkage): a fixture shared library: this function is its exported ABI

int fake_bystander(void) { return 7; }

// NOLINTEND(misc-use-internal-linkage)
