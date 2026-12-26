# SPDX-License-Identifier: Apache-2.0
"""Run smooth_curve.py, then ask BLASius which libraries did the work."""

import blasius.dropin  # first, here too

import smooth_curve  # runs the program and prints its table

print()
print(blasius.dropin.report())
print("NumPy used", blasius.get_slot_info(blasius.dense_ilp64).provider_name)
print("SciPy used", blasius.get_slot_info(blasius.dense_lp64).provider_name)
