# SPDX-License-Identifier: Apache-2.0
"""The smooth curve with PyTorch: eager, with a gradient, compiled, exported and as a package.

It needs PyTorch 2.6 or newer for the CPU, `pip install "blasius[torch]"` with BLASius 0.2 or newer, and a
C++ compiler for the compiled parts. PyTorch keeps its own library unless you name one for BLASius before
the program starts:

    BLASIUS_DENSE_LP64_PROVIDER=shipped-baseline python smooth_curve_torch.py

BLASius then serves the factorisation, the solves and the products of two matrices. It doesn't serve
PyTorch's convolutions in float32 or its products of whole batches (`bmm`). This program has neither.
"""

import tempfile
from pathlib import Path

import blasius.dropin  # first, before PyTorch

import torch

torch.set_default_dtype(torch.float64)

n = 400
x = 10 * torch.arange(n) / (n - 1)
y = torch.sin(x) + 0.1 * torch.cos(37 * x)
new = torch.tensor([0.5, 2.5, 5.0, 7.5, 9.5])


def kernel(a, b, length=1.0):
    """How alike the points of a and b are. With a larger length, points further apart still count."""
    return torch.exp(-(((a[:, None] - b[None, :]) / length) ** 2) / 2)


def fit(x, y, length=1.0):
    """The Cholesky factor and the weights. BLASius serves all three calls."""
    L = torch.linalg.cholesky(kernel(x, x, length) + 0.01 * torch.eye(n))
    z = torch.linalg.solve_triangular(L, y[:, None], upper=False)
    return L, torch.linalg.solve_triangular(L.mT, z, upper=True)


class Curve(torch.nn.Module):
    def forward(self, new, x, y):
        L, alpha = fit(x, y)
        Ks = kernel(new, x)
        mean = (Ks @ alpha)[:, 0]
        V = torch.linalg.solve_triangular(L, Ks.mT, upper=False)
        return mean, 2 * torch.sqrt(1 - torch.sum(V**2, dim=0))


def log_likelihood(length):
    """How well a length explains the points: the higher, the better."""
    L, alpha = fit(x, y, length)
    return -y @ alpha[:, 0] / 2 - torch.log(torch.diag(L)).sum() - n / 2 * torch.log(torch.tensor(2 * torch.pi))


def table(title, mean, error):
    print("     x   sin(x)    curve  error bar  ", title)
    for row in zip(new, torch.sin(new), mean, error):
        print("{:6.4f}  {:7.4f}  {:7.4f}     {:6.4f}".format(*map(float, row)))


curve = Curve()
table("eager", *curve(new, x, y))

# Which way to change the length, from 1, to explain the points better.
print(f"grad: {torch.func.grad(log_likelihood)(torch.tensor(1.0)):.4f}")

table("torch.compile", *torch.compile(curve)(new, x, y))

# The program as data, which another process can load without this source.
program = torch.export.export(curve, (new, x, y))
table("torch.export", *program.module()(new, x, y))

# The same as compiled code in one file: AOTInductor.
with tempfile.TemporaryDirectory() as folder:
    package = torch._inductor.aoti_compile_and_package(program, package_path=str(Path(folder) / "curve.pt2"))
    table("AOTInductor", *torch._inductor.aoti_load_package(package)(new, x, y))
