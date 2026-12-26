# SPDX-License-Identifier: Apache-2.0
"""Change the library between two calls of a compiled function. JAX compiles it only once."""

import blasius.dropin  # first, here too

import jax

from smooth_curve_jax import curve, new  # runs the program and prints its tables


@jax.jit
def compiled(new):
    print("JAX is compiling")  # this runs while JAX compiles the function, and not when you call it again
    return curve(new)


print()
for library in "shipped-baseline", "scipy-openblas":
    blasius.set_provider(blasius.dense_all, name=library)
    mean, error = compiled(new)
    print(f"{mean[0]:.4f} from {blasius.get_slot_info(blasius.dense_ilp64).provider_name}")
