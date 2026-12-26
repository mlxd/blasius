# SPDX-License-Identifier: Apache-2.0
"""Run the JAX and PyTorch programs of the tutorials (examples/tutorials/python), and check that
BLASius served them. What they print is compared with docs/tutorials/jax.md and pytorch.md.

Run with pytest by CMakeLists.txt beside this file, one test per call, with the tooling venv's
interpreter. The program runs in another one, `--python`: for JAX the environment of
jax.<version>.install, and for PyTorch one of BLASIUS_TEST_TORCH, with the packages of
python.torch_build in front.
"""

from __future__ import annotations

import json
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
PROGRAMS = ROOT / "examples" / "tutorials" / "python"
sys.path[:0] = [str(ROOT / "tests" / "python"), str(Path(__file__).resolve().parent)]
from check_tutorials import assert_in_order, shown, wheels  # noqa: E402
from wheel_check import child_env  # noqa: E402

ROW = re.compile(r"^\d+\.\d{4}  +-?\d+\.\d{4}  +-?\d+\.\d{4}  +\d+\.\d{4}$", re.M)

# Runs a program as `python program.py` does, and then writes what JSON says about it to result.json.
RUN = """
import ctypes, json, runpy, sys
program = runpy.run_path(sys.argv[1], run_name="__main__")
result = {}
{more}
open("result.json", "w").write(json.dumps(result))
"""

# The slope at 1 by a small step to each side, which owes nothing to grad, and one length at a time.
JAX = """
if len(sys.argv) > 2:
    result.update(calls=ctypes.CDLL(sys.argv[2]).jxt_calls())
f = program["log_likelihood"]
result.update(slope=float(f(1 + 1e-4) - f(1 - 1e-4)) / 2e-4, single=[float(f(v)) for v in (0.5, 1.0, 2.0, 4.0)])
"""
TORCH = """
import blasius, torch
result.update(active=blasius.get_slot_info(blasius.dense_lp64).active)
if len(sys.argv) > 2:
    lib = ctypes.CDLL(sys.argv[2])
    lib.counted_name.restype, lib.counted_get.restype = ctypes.c_char_p, ctypes.c_ulong
    result.update(calls={lib.counted_name(i).decode(): lib.counted_get(i) for i in range(lib.counted_size())})
f = lambda v: float(program["log_likelihood"](torch.tensor(v, dtype=torch.float64)))
result.update(slope=(f(1 + 1e-4) - f(1 - 1e-4)) / 2e-4)
"""


def run(a, name: str, more: str, *args: str, **settings: str) -> tuple[str, dict]:
    """What the program printed, and the result that RUN and `more` make."""
    p = subprocess.run([a.python, "-B", "-c", RUN.replace("{more}", more), PROGRAMS / name, *args],
                       env=child_env(BLASIUS_CONFIG="", **settings), cwd=a.tmp, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True)
    print(p.stdout)
    assert p.returncode == 0, f"exit status {p.returncode}"
    return p.stdout, json.loads((a.tmp / "result.json").read_text())


def python(a, program: Path, **settings: str) -> str:
    """What `python <program>` prints, without the log of PyTorch's compiler."""
    p = subprocess.run([a.python, "-B", program], env=child_env(BLASIUS_CONFIG="", **settings), cwd=a.tmp,
                       capture_output=True, text=True)
    print(p.stdout, p.stderr)
    assert p.returncode == 0, f"exit status {p.returncode}"
    return p.stdout


def check_tables(output: str, count: int) -> None:
    """The program printed the table of the NumPy page `count` times."""
    page = ROW.findall((ROOT / "docs" / "tutorials" / "numpy-scipy.md").read_text())
    assert len(page) == 5
    assert ROW.findall(output) == page * count


def check_slope(output: str, result: dict) -> None:
    assert abs(float(re.search(r"^grad: (\S+)$", output, re.M)[1]) - result["slope"]) < 1e-3


def test_jax(a) -> None:
    output, result = run(a, "smooth_curve_jax.py", JAX, JAX_PLATFORMS="cpu")
    assert_in_order(shown("jax.md")[0], output)
    check_tables(output, 2)
    check_slope(output, result)
    batch = [float(value) for value in re.findall(r"^vmap: .* (\S+)$", output, re.M)]
    assert len(batch) == 4 and all(abs(p - q) < 1e-3 for p, q in zip(batch, result["single"])), (batch, result)


def test_jax_served(a) -> None:
    """Every Cholesky factorisation reaches the provider. This one (tests/addons/jax/provider.c) counts
    them, and its result is wrong on purpose, so the curve is wrong too."""
    output, result = run(a, "smooth_curve_jax.py", JAX, a.provider, JAX_PLATFORMS="cpu",
                         BLASIUS_DENSE_LP64_PROVIDER=f"{a.provider},prefix=jxt_",
                         BLASIUS_DENSE_ILP64_PROVIDER=f"{a.provider},prefix=jxt_,suffix=64_")
    assert result["calls"] == 7, result  # eager, jit, grad, and four in the batch
    assert "0.4748" not in output


def test_jax_library(a) -> None:
    """The library changes from outside, and under a compiled function. Without BLASius the program runs too."""
    tables, ours, other, swapped = shown("jax.md")
    program = PROGRAMS / "who_served_jax.py"
    settings = dict(JAX_PLATFORMS="cpu", PYTHONPATH=str(wheels(a, "scipy_openblas32", "scipy_openblas64")))
    assert python(a, program, **settings) == f"{tables}\n{ours}"
    assert python(a, program, **settings, BLASIUS_DENSE_ALL_PROVIDER="scipy-openblas") == f"{tables}\n{other}"
    assert python(a, PROGRAMS / "swap_jax.py", **settings) == f"{tables}\n{swapped}"
    assert python(a, without_import(a, "smooth_curve_jax.py"), **settings) == tables


def without_import(a, name: str) -> Path:
    """The program without its line `import blasius.dropin`, as the pages suggest for a Mac."""
    text, count = re.subn(r"^import blasius\.dropin .*\n", "", (PROGRAMS / name).read_text(), flags=re.M)
    assert count == 1
    plain = a.tmp / name
    plain.write_text(text)
    return plain


def torch_settings(a) -> dict[str, str]:
    return dict(PYTHONPATH=str(a.torch / "packages"), OMP_NUM_THREADS="2", TORCHINDUCTOR_CACHE_DIR=str(a.tmp / "inductor"))


def test_torch(a) -> None:
    """With a provider named, it gets the calls of all five ways to run the curve, and of the gradient."""
    provider = a.torch / "libcount_a.so"
    output, result = run(a, "smooth_curve_torch.py", TORCH, str(provider), **torch_settings(a),
                         BLASIUS_DENSE_LP64_PROVIDER=f"{provider},prefix=cnt_")
    assert_in_order(shown("pytorch.md")[0], output)
    check_tables(output, 4)
    check_slope(output, result)
    calls = {name: n for name, n in result["calls"].items() if n}
    print(calls)
    # Eager, the gradient, torch.compile, torch.export and AOTInductor: a factorisation each.
    assert calls["dpotrf_"] == 5 and calls["dtrsm_"] >= 14 and calls["dgemm_"] >= 4, calls


def test_torch_alone(a) -> None:
    """With none named, PyTorch keeps its own library, and the answers are the same."""
    output, result = run(a, "smooth_curve_torch.py", TORCH, **torch_settings(a))
    assert not result["active"]
    check_tables(output, 4)


def test_torch_library(a) -> None:
    """PyTorch is served only when a provider is named. That changes from outside, and under a compiled module."""
    _, alone, other, swapped = shown("pytorch.md")
    program = PROGRAMS / "who_served_torch.py"
    settings = torch_settings(a)
    settings["PYTHONPATH"] += f"{os.pathsep}{wheels(a, 'scipy_openblas32', 'scipy_openblas64')}"
    for expected, output in (
            (alone, python(a, program, **settings)),
            (other, python(a, program, **settings, BLASIUS_DENSE_PROVIDER="scipy-openblas")),
            (other, python(a, program, **settings, BLASIUS_DENSE_ALL_PROVIDER="scipy-openblas")),
            (swapped, python(a, PROGRAMS / "swap_torch.py", **settings))):
        check_tables(output, 4)
        assert output.endswith(f"\n\n{expected}")
    check_tables(python(a, without_import(a, "smooth_curve_torch.py"), **settings), 4)
