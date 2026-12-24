/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_test_nocore.h
 * @brief Test helper: stop the calling process from producing a core dump.
 *
 * Every test process that is expected to abort or crash (death tests,
 * crash fixtures) calls blasius_test_no_core_dumps() before the fatal
 * event, normally first thing in the forked child or in main(). Without
 * it, each intentional abort is piped to the system core handler, which can
 * take minutes per dump (systemd-coredump) while the test still passes.
 *
 * It sets RLIMIT_CORE to 0 (the portable part) and, on Linux, clears the
 * dumpable flag so a core handler pipe is not used either. Both are
 * inherited across fork and exec. Header-only; usable from C and C++.
 */
#ifndef BLASIUS_TEST_NOCORE_H
#define BLASIUS_TEST_NOCORE_H

#if !defined(_WIN32)
#include <sys/resource.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif

/**
 * @brief Turn off core dumps for the calling process: RLIMIT_CORE 0 and, on Linux, not dumpable.
 *
 * Call it in a test process that aborts or crashes on purpose: a core dump goes
 * to systemd-coredump and can stall the test for minutes. A no-op on Windows.
 */
static inline void blasius_test_no_core_dumps(void) {
    struct rlimit rl;
    rl.rlim_cur = 0;
    rl.rlim_max = 0;
    (void)setrlimit(RLIMIT_CORE, &rl);
#if defined(__linux__)
    (void)prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#endif
}
#else
static inline void blasius_test_no_core_dumps(void) {}
#endif

#endif /* BLASIUS_TEST_NOCORE_H */
