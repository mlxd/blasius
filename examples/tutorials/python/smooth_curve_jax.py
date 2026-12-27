# SPDX-License-Identifier: Apache-2.0
"""The smooth curve with JAX: eager, compiled, with a gradient and in a batch.

It needs JAX on the CPU, and `pip install "blasius[jax]"` with BLASius 0.2 or newer. BLASius serves the
factorisation and the solves. It doesn't serve JAX's products and convolutions: JAX compiles them itself.
"""

import blasius.dropin  # first, before JAX

import jax
import jax.numpy as jnp
from jax.scipy.linalg import cholesky, solve_triangular

jax.config.update("jax_enable_x64", True)

n = 400
x = 10 * jnp.arange(n) / (n - 1)
y = jnp.sin(x) + 0.1 * jnp.cos(37 * x)
new = jnp.array([0.5, 2.5, 5.0, 7.5, 9.5])


def kernel(a, b, length=1.0):
    """How alike the points of a and b are. With a larger length, points further apart still count."""
    return jnp.exp(-(((a[:, None] - b[None, :]) / length) ** 2) / 2)


def fit(length=1.0):
    """The Cholesky factor and the weights. BLASius serves all three calls."""
    L = cholesky(kernel(x, x, length) + 0.01 * jnp.eye(n), lower=True)
    z = solve_triangular(L, y, lower=True)
    return L, solve_triangular(L, z, lower=True, trans="T")


def curve(new):
    L, alpha = fit()
    Ks = kernel(new, x)
    mean = Ks @ alpha  # a product, so not served by BLASius
    V = solve_triangular(L, Ks.T, lower=True)
    return mean, 2 * jnp.sqrt(1 - jnp.sum(V**2, axis=0))


def log_likelihood(length):
    """How well a length explains the points: the higher, the better."""
    L, alpha = fit(length)
    return -y @ alpha / 2 - jnp.sum(jnp.log(jnp.diag(L))) - n / 2 * jnp.log(2 * jnp.pi)


def table(title, mean, error):
    print("     x   sin(x)    curve  error bar  ", title)
    for row in zip(new, jnp.sin(new), mean, error):
        print("{:6.4f}  {:7.4f}  {:7.4f}     {:6.4f}".format(*map(float, row)))


table("eager", *curve(new))
table("jit", *jax.jit(curve)(new))

# Which way to change the length, from 1, to explain the points better.
print(f"grad: {jax.jit(jax.grad(log_likelihood))(1.0):.4f}")

# Four lengths at once: a batch of four matrices.
lengths = jnp.array([0.5, 1.0, 2.0, 4.0])
for length, value in zip(lengths, jax.jit(jax.vmap(log_likelihood))(lengths)):
    print(f"vmap: length {length:.1f}, log likelihood {value:.4f}")
