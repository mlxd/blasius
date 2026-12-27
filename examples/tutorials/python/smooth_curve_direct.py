# SPDX-License-Identifier: Apache-2.0
"""Find the same smooth curve by calling BLASius directly, which works on a Mac too."""

import ctypes

import blasius
import numpy as np

lib = ctypes.CDLL(blasius.get_library())

# The standard CBLAS values, for matrices stored row by row as NumPy does.
ROW_MAJOR, NO_TRANS, TRANS, LOWER, NON_UNIT, LEFT = 101, 111, 112, 122, 131, 141


def cholesky(a):
    """The lower triangle L, for which L times its transpose is a."""
    l = a.copy()
    if lib.blasius_LAPACKE_dpotrf(ROW_MAJOR, ctypes.c_char(b"L"), len(l), l.ctypes, len(l)) != 0:
        raise ValueError("the matrix has no Cholesky factorisation")
    return l


def solve_triangular(l, b, trans=NO_TRANS):
    """The x for which l times x is b, or with TRANS the transpose of l times x."""
    x = b.copy()
    columns = x.size // len(l)
    lib.blasius_cblas_dtrsm(ROW_MAJOR, LEFT, LOWER, trans, NON_UNIT, len(l), columns,
                            ctypes.c_double(1), l.ctypes, len(l), x.ctypes, columns)
    return x


def multiply(a, x):
    """The matrix a times the vector x."""
    y = np.empty(len(a))
    lib.blasius_cblas_dgemv(ROW_MAJOR, NO_TRANS, *a.shape, ctypes.c_double(1), a.ctypes, a.shape[1],
                            x.ctypes, 1, ctypes.c_double(0), y.ctypes, 1)
    return y


def kernel(a, b):
    """How alike the points of a and b are: 1 at the same place, less further away."""
    return np.exp(-((a[:, None] - b[None, :]) ** 2) / 2)


# From here on it's the program you know from smooth_curve.py.
n = 400
x = 10 * np.arange(n) / (n - 1)
y = np.sin(x) + 0.1 * np.cos(37 * x)
K = kernel(x, x) + 0.01 * np.eye(n)

L = cholesky(K)
z = solve_triangular(L, y)
alpha = solve_triangular(L, z, TRANS)

new = np.array([0.5, 2.5, 5.0, 7.5, 9.5])
Ks = kernel(new, x)
mean = multiply(Ks, alpha)
V = solve_triangular(L, Ks.T)
error = 2 * np.sqrt(1 - np.sum(V**2, axis=0))

print("     x   sin(x)    curve  error bar")
for row in zip(new, np.sin(new), mean, error):
    print("{:6.4f}  {:7.4f}  {:7.4f}     {:6.4f}".format(*row))
print("BLASius used", blasius.get_slot_info(blasius.dense_lp64).provider_name)
