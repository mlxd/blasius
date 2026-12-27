# SPDX-License-Identifier: Apache-2.0
"""Run a program, and check what it printed against `solve`: the same Gaussian process regression in
Python, with no BLAS at all."""

import math
import subprocess
from operator import mul
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
POINTS = (0.5, 2.5, 5.0, 7.5, 9.5)


def solve(n: int = 400) -> list[tuple[float, float, float, float]]:
    """Point, sin(point), curve and error bar at each of POINTS: plain loops, no library."""
    x = [10 * i / (n - 1) for i in range(n)]
    y = [math.sin(a) + 0.1 * math.cos(37 * a) for a in x]
    lower: list[list[float]] = []
    for i in range(n):
        row: list[float] = []
        for j in range(i):
            row.append((math.exp(-(x[i] - x[j]) ** 2 / 2) - sum(map(mul, row, lower[j]))) / lower[j][j])
        row.append(math.sqrt(1 + 0.01 - sum(v * v for v in row)))
        lower.append(row)

    def forward(b: list[float]) -> list[float]:
        z: list[float] = []
        for row, value in zip(lower, b):
            z.append((value - sum(map(mul, z, row))) / row[-1])
        return z

    z = forward(y)
    out = []
    for p in POINTS:
        v = forward([math.exp(-(p - a) ** 2 / 2) for a in x])
        # Ks alpha = (L^-1 Ks^T)^T (L^-1 y), so the mean needs no second solve.
        out.append((p, math.sin(p), sum(map(mul, v, z)), 2 * math.sqrt(1 - sum(a * a for a in v))))
    return out


def table(n: int = 400) -> str:
    """The table as every tutorial program prints it, in any language."""
    rows = ("{:6.4f}  {:7.4f}  {:7.4f}     {:6.4f}\n".format(*row) for row in solve(n))
    return "     x   sin(x)    curve  error bar\n" + "".join(rows)


def run(cmd, status: int = 0, **kw) -> subprocess.CompletedProcess:
    p = subprocess.run([str(c) for c in cmd], text=True, errors="replace", capture_output=True, **kw)
    assert p.returncode == status, f"{' '.join(str(c) for c in cmd)}: {p.returncode}\n{p.stdout}{p.stderr}"
    return p


def check_program(program, env, second) -> None:
    """The program's table, and the library it names: with nothing set, with another one in the
    environment, and with one that isn't there."""
    spec, library = second
    baseline = f"BLASius used libblasius_openblas_lp64{library.suffix}\n"
    assert run([program], env=env).stdout == table() + baseline
    assert run([program], env=env | {"BLASIUS_DENSE_PROVIDER": spec}).stdout == table() + f"BLASius used {library.name}\n"
    missing = run([program], env=env | {"BLASIUS_DENSE_PROVIDER": "/nowhere/libnone.so"})
    assert "/nowhere/libnone.so" in missing.stderr and "could not be used" in missing.stderr, missing.stderr
    assert missing.stdout == table() + baseline
