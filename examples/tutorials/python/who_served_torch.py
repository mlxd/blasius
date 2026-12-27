# SPDX-License-Identifier: Apache-2.0
"""Run smooth_curve_torch.py, then ask BLASius whether it served PyTorch, and with which library."""

import blasius.dropin  # first, here too

import smooth_curve_torch  # runs the program and prints its tables

print()
print("PyTorch used", blasius.get_slot_info(blasius.dense_lp64).provider_name or "its own library")
