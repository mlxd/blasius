// SPDX-License-Identifier: Apache-2.0
/**
 * @file prototype_oracle.c
 * @brief C entry points into the prototype walker (prototype/rebind_fast.h), so the tests can
 *        compare the module's rewrite set with the prototype's.
 */
// NOLINTBEGIN(misc-use-internal-linkage): C entry points the C++ tests declare and call

// NOLINTNEXTLINE(bugprone-reserved-identifier): the glibc feature-test macro for dlinfo and dl_iterate_phdr
#define _GNU_SOURCE
#include "prototype/rebind_fast.h"

/** @brief Record the objects mapped now, before the load the prototype will rebind. */
void blasius_prototype_snapshot(void) { rb_snapshot(); }

/** @brief Run the prototype's rebinding on @p handle's new objects and report its counts through @p rebound_fn and @p rebound_data. */
void blasius_prototype_rebind(void* handle, int* rebound_fn, int* rebound_data) {
    rb_stats st;
    /* NOLINTNEXTLINE(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling): memset_s is Annex K, absent from glibc */
    memset(&st, 0, sizeof st);
    rf_apply(handle, &st, 0);
    *rebound_fn = st.rebound_fn;
    *rebound_data = st.rebound_data;
}
// NOLINTEND(misc-use-internal-linkage)
