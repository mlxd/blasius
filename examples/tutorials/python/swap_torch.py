# SPDX-License-Identifier: Apache-2.0
"""Change the library between two calls of a compiled module. PyTorch compiles it only once."""

import blasius.dropin  # first, here too

blasius.set_provider(blasius.dense_lp64, name="shipped-baseline")  # before PyTorch, so that BLASius serves it

import torch

from smooth_curve_torch import curve, new, x, y  # runs the program and prints its tables

compiled = torch.compile(curve)
compiled(new, x, y)

print()
torch.compiler.set_stance("fail_on_recompile")  # from here on, compiling again would be an error
for library in "shipped-baseline", "scipy-openblas":
    blasius.set_provider(blasius.dense_lp64, name=library)
    mean, error = compiled(new, x, y)
    print(f"{mean[0]:.4f} from {blasius.get_slot_info(blasius.dense_lp64).provider_name}")
