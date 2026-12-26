# SPDX-License-Identifier: Apache-2.0
"""Run the programs of the Python tutorials (examples/tutorials/python), and compare what they print
with the output shown on docs/tutorials/numpy-scipy.md.

Run with pytest by CMakeLists.txt beside this file, with the tooling venv's interpreter. The programs
run in the environment of the blasius wheel that python.wheel_build installed, with the NumPy and SciPy
of python.dropin_install. The providers they change to are the scipy-openblas32 and scipy-openblas64 wheels of
the tooling venv, and, in the place of oneMKL, the OpenBLAS inside the SciPy and NumPy wheels.
"""

from __future__ import annotations

import importlib.util
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
PROGRAMS = ROOT / "examples" / "tutorials" / "python"
TUTORIALS = ROOT / "docs" / "tutorials"
sys.path.insert(0, str(ROOT / "tests" / "python"))
from wheel_check import dropin_env, dropin_packages, load_state  # noqa: E402

BLOCK = re.compile(r"^```text\n(.*?)^```$", re.M | re.S)


def shown(page: str = "numpy-scipy.md") -> list[str]:
    """The outputs on the page, in order."""
    return BLOCK.findall((TUTORIALS / page).read_text())


def python(a, *args, fails: bool = False, path: str = "", **settings: str) -> str:
    """What `python <args>` prints, on both streams; `path` replaces the PYTHONPATH."""
    work = Path(a.work)
    env = dropin_env(work, **settings)
    if path:
        env["PYTHONPATH"] = path
    p = subprocess.run([load_state(work)["python"], "-B", *map(str, args)], env=env, cwd=a.tmp,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(p.stdout)
    assert (p.returncode != 0) == fails, f"exit status {p.returncode}"
    return p.stdout


def assert_in_order(expected: str, output: str) -> None:
    """Every line of `expected` is a line of `output`, in the same order. There may be others between them."""
    lines = iter(output.splitlines())
    for want in filter(None, expected.splitlines()):
        assert want in lines, f"not printed, or not in this order: {want}"


def bundled(a, package: str) -> Path:
    """The OpenBLAS inside the NumPy or SciPy wheel."""
    (library,) = (dropin_packages(Path(a.work)) / f"{package}.libs").glob("libscipy_openblas*.so")
    return library


def test_smooth_curve(a) -> None:
    """The first program prints what the page shows, and nothing else."""
    assert python(a, PROGRAMS / "smooth_curve.py") == shown()[0]


def test_import_line(a) -> None:
    """The import that the page explains is the one in the program."""
    assert shown()[1].strip() in (PROGRAMS / "smooth_curve.py").read_text().splitlines()


def test_import_first(a) -> None:
    assert_in_order(shown()[2], python(a, "-c", "import numpy, blasius.dropin", fails=True))


def test_who_served(a) -> None:
    assert_in_order(shown()[0] + shown()[3], python(a, PROGRAMS / "who_served.py"))


def wheels(a, *packages: str) -> Path:
    """A folder for PYTHONPATH with these packages of the tooling venv, as if pip had put them there."""
    extra = a.tmp / "wheels"
    extra.mkdir()
    for package in packages:
        spec = importlib.util.find_spec(package)
        assert spec, f"the tooling venv has no {package}: pip install {package.replace('_', '-')}"
        (extra / package).symlink_to(Path(spec.origin).parent)
    return extra


def with_wheels(a, *packages: str) -> str:
    """The same, after the drop-in tests' packages."""
    return os.pathsep.join(map(str, (dropin_packages(Path(a.work)), wheels(a, *packages))))


def test_scipy_only(a) -> None:
    """BLASIUS_DENSE_PROVIDER moves SciPy and leaves NumPy where it was."""
    output = python(a, PROGRAMS / "who_served.py", path=with_wheels(a, "scipy_openblas32"),
                    BLASIUS_DENSE_PROVIDER="scipy-openblas")
    assert_in_order(shown()[0] + shown()[4], output)


def test_both(a) -> None:
    """BLASIUS_DENSE_ALL_PROVIDER moves both."""
    output = python(a, PROGRAMS / "who_served.py", path=with_wheels(a, "scipy_openblas32", "scipy_openblas64"),
                    BLASIUS_DENSE_ALL_PROVIDER="scipy-openblas")
    assert_in_order(shown()[0] + shown()[5], output)


def test_each_width(a) -> None:
    """Both widths on another library, each through the variable that the page names for it."""
    numpy, scipy = bundled(a, "numpy"), bundled(a, "scipy")
    expected = shown()[6].replace("NumPy used libmkl_rt.so.3", f"NumPy used {numpy.name}")
    expected = expected.replace("SciPy used libmkl_rt.so.3", f"SciPy used {scipy.name}")
    assert numpy.name in expected and scipy.name in expected
    output = python(a, PROGRAMS / "who_served.py", BLASIUS_DENSE_ILP64_PROVIDER=f"{numpy},prefix=scipy_,suffix=64_",
                    BLASIUS_DENSE_LP64_PROVIDER=f"{scipy},prefix=scipy_")
    assert_in_order(shown()[0] + expected, output)


def test_direct(a) -> None:
    """The program for Macs: the same table without the drop-in, and the provider changes from outside."""
    program = PROGRAMS / "smooth_curve_direct.py"
    assert "dropin" not in program.read_text()
    assert python(a, program) == shown()[0] + "BLASius used libblasius_openblas_lp64.so\n"
    output = python(a, program, path=with_wheels(a, "scipy_openblas32"), BLASIUS_DENSE_PROVIDER="scipy-openblas")
    assert output == shown()[0] + "BLASius used libscipy_openblas.so\n"


def test_no_such_library(a) -> None:
    """A library that isn't there: a message, and the same answers."""
    output = python(a, PROGRAMS / "who_served.py", BLASIUS_DENSE_PROVIDER=str(a.tmp / "libnone.so"))
    assert "could not be used" in output
    assert_in_order(shown()[0] + shown()[3], output)


def test_run_unchanged(a) -> None:
    """The program without its import, started with `python -m blasius run`."""
    text = (PROGRAMS / "smooth_curve.py").read_text()
    plain = a.tmp / "smooth_curve.py"
    plain.write_text(text.replace(shown()[1], ""))
    assert "blasius" not in plain.read_text()
    assert python(a, "-m", "blasius", "run", plain) == shown()[0]


def test_picture(a) -> None:
    """The committed picture is the one that draw_curve.py draws, up to the last digit of a coordinate."""
    python(a, PROGRAMS / "draw_curve.py", "new.svg")
    new, old = (a.tmp / "new.svg").read_text(), (TUTORIALS / "smooth-curve.svg").read_text()
    number = re.compile(r"\d+\.\d+")
    assert number.sub("#", new) == number.sub("#", old)
    assert all(abs(float(p) - float(q)) < 0.11 for p, q in zip(number.findall(new), number.findall(old)))
