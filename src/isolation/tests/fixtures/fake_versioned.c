// SPDX-License-Identifier: Apache-2.0
/**
 * @file fake_versioned.c
 * @brief A library that defines fake_hidden only under a hidden (non-default) version,
 *        fake_hidden@VER_1 (fake_hidden_v1.S).
 *
 * dlsym does not see such a definition, so rebinding must not either: the
 * unversioned reference below stays bound to the intruder.
 */
extern int fake_hidden(void);
extern __attribute__((visibility("default"), noinline)) int fake_call_hidden(void) { return fake_hidden(); }
