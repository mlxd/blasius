# SPDX-License-Identifier: Apache-2.0
"""Run smooth_curve_jax.py, then ask BLASius which library JAX's calls go to."""

import blasius.dropin  # first, here too

import smooth_curve_jax  # runs the program and prints its tables

print()
print("JAX used", blasius.get_slot_info(blasius.dense_ilp64).provider_name)
