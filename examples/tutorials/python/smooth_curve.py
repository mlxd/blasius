# SPDX-License-Identifier: Apache-2.0
"""Find a smooth curve, with error bars, through noisy points."""

import blasius.dropin  # first, before NumPy and SciPy

import numpy as np
from scipy.linalg import cholesky, solve_triangular


def kernel(a, b):
    """How alike the points of a and b are: 1 at the same place, less further away."""
    return np.exp(-((a[:, None] - b[None, :]) ** 2) / 2)


# 400 measurements of sin(x), each a little off.
n = 400
x = 10 * np.arange(n) / (n - 1)
y = np.sin(x) + 0.1 * np.cos(37 * x)

# Every point against every other one. The 0.01 says how noisy the measurements are.
K = kernel(x, x) + 0.01 * np.eye(n)

# Find the weights alpha for which K times alpha is y.
L = cholesky(K, lower=True)
z = solve_triangular(L, y, lower=True)
alpha = solve_triangular(L, z, lower=True, trans="T")

# The curve and its error bars at five new points.
new = np.array([0.5, 2.5, 5.0, 7.5, 9.5])
Ks = kernel(new, x)
mean = Ks @ alpha
V = solve_triangular(L, Ks.T, lower=True)
error = 2 * np.sqrt(1 - np.sum(V**2, axis=0))

print("     x   sin(x)    curve  error bar")
for row in zip(new, np.sin(new), mean, error):
    print("{:6.4f}  {:7.4f}  {:7.4f}     {:6.4f}".format(*row))
