// SPDX-License-Identifier: Apache-2.0
/**
 * @file prototype_oracle.c
 * @brief C entry points into the prototype walker (prototype/rebind_fast.h), so the tests can
 *        compare the module's rewrite set with the prototype's.
 */

#include "prototype/rebind_fast.h"

/** @brief Record the objects mapped now, before the load the prototype will rebind. */
extern void blasius_prototype_snapshot(void) { rb_snapshot(); }

/** @brief Run the prototype's rebinding on @p handle's new objects and report its counts through @p rebound_fn and @p rebound_data. */
extern void blasius_prototype_rebind(void* handle, int* rebound_fn, int* rebound_data) {
    rb_stats st = {0};
    rf_apply(handle, &st, 0);
    *rebound_fn = st.rebound_fn;
    *rebound_data = st.rebound_data;
}
