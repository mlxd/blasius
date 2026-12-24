// SPDX-License-Identifier: Apache-2.0
/**
 * @file fake_core.c
 * @brief A provider's own dependency (DT_NEEDED of fake_provider): the second object in the owned
 *        set.
 *
 * Reports tag 3.
 */
// NOLINTBEGIN(misc-use-internal-linkage): a fixture shared library: these functions are its exported ABI

int fake_core_kernel(void) { return 3; }
// NOLINTEND(misc-use-internal-linkage)
