// SPDX-License-Identifier: Apache-2.0
/**
 * @file fake_versioned.c
 * @brief Defines fake_hidden only under a hidden (non-default) version, fake_hidden@VER_1.
 *
 * dlsym does not see such a definition, so rebinding must not either: the
 * unversioned reference below stays bound to the intruder.
 *
 * The version comes from a `.symver` directive. It is no instruction, so it is the
 * same on every processor. GCC has an attribute for it, symver, but Clang does not.
 */
extern __attribute__((visibility("default"), noinline)) int fake_hidden_v1(void) { return 1; }
// NOLINTNEXTLINE(portability-no-assembler): .symver is how a C source defines a versioned symbol
__asm__(".symver fake_hidden_v1, fake_hidden@VER_1");

extern int fake_hidden(void);
extern __attribute__((visibility("default"), noinline)) int fake_call_hidden(void) { return fake_hidden(); }
