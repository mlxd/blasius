# SPDX-License-Identifier: Apache-2.0
"""An installed program gives the same results through the drop-in libraries as without them.

The program is run as it is, first alone, then with the drop-in directory on LD_LIBRARY_PATH and
with LD_PRELOAD. BLASius's own log shows that it served the calls.

    --program numpy    a distribution's NumPy (its libraries are found by name; a wheel's are not)
    --program octave   Octave, run as a program only
    --program julia    Julia, whose libblastrampoline is given the library to forward to instead
"""

import os
import re
import shutil
import subprocess
from pathlib import Path

import pytest

SKIP_TAG = "BLASIUS_SKIP"
HERE = Path(__file__).resolve().parent


@pytest.fixture(scope="module")
def command(request) -> list[str]:
    program, exe = request.config.getoption("--program"), request.config.getoption("--exe")
    if not shutil.which(exe):
        pytest.skip(f"{SKIP_TAG}: no {exe}")
    if program == "octave":
        return [exe, "--no-gui", "--norc", "--quiet", str(HERE / "octave_results.m")]
    if program == "julia":
        return [exe, "--startup-file=no", str(HERE / "julia_results.jl")]
    linked = subprocess.run([exe, "-I", "-c", "import numpy.linalg._umath_linalg as m; print(m.__file__)"], text=True,
                            capture_output=True)
    if linked.returncode:
        pytest.skip(f"{SKIP_TAG}: {exe} has no NumPy")
    needed = subprocess.run(["ldd", linked.stdout.strip()], text=True, capture_output=True).stdout
    if not re.search(r"lib(blas|cblas|lapack)\.so\.3", needed):
        pytest.skip(f"{SKIP_TAG}: the NumPy of {exe} does not look for libblas.so.3")
    return [exe, "-I", str(HERE / "numpy_results.py")]


def run(command, **extra) -> tuple[str, str]:
    env = {k: v for k, v in os.environ.items() if not k.startswith(("BLASIUS_", "LD_"))}
    env |= {"BLASIUS_CONFIG": "", "BLASIUS_LOG": "info", "OPENBLAS_NUM_THREADS": "1", "BLASIUS_THREADS": "1", **extra}
    p = subprocess.run(command, env=env, text=True, capture_output=True, timeout=600)
    assert p.returncode == 0, f"{extra}\n{p.stdout}{p.stderr}"
    assert len(p.stdout.splitlines()) > 15, p.stdout + p.stderr
    return p.stdout, p.stderr


def numbers(text: str) -> dict[str, list[float]]:
    return {line.split()[0]: [float(x) for x in line.split()[1:]] for line in text.splitlines()}


@pytest.fixture(scope="module")
def alone(command) -> str:
    out, log = run(command)
    assert "blasius" not in log
    return out


@pytest.mark.parametrize("provider", ["baseline", "system"])
@pytest.mark.parametrize("how", ["path", "preload"])
def test_same_results(how, provider, command, alone, request):
    dropin = request.config.getoption("--dropin")
    width = "lp64"
    if request.config.getoption("--program") == "julia":
        if how == "preload":
            pytest.skip("not for Julia")
        env, width = {}, "ilp64"
        command = [*command, str(dropin / "liblapacke64_.so.3")]
    else:
        env = {"LD_LIBRARY_PATH": str(dropin)} if how == "path" else {"LD_PRELOAD": str(dropin / "liblapacke.so.3")}
    if provider == "system":
        lib = request.config.getoption(f"--openblas-{width}")
        if not lib:
            pytest.skip(f"{SKIP_TAG}: no system OpenBLAS")
        env[f"BLASIUS_DENSE_{width.upper()}_PROVIDER"] = lib
    out, log = run(command, **env)
    served = re.search(rf"swapped {width} from no provider to '([^']+)'", log)
    assert served, f"BLASius served nothing:\n{log}"
    assert (f"libblasius_openblas_{width}" in served[1]) == (provider == "baseline"), served[1]
    assert "refusing" not in log, log
    want, got = numbers(alone), numbers(out)
    assert want.keys() == got.keys()
    for name, values in want.items():
        assert got[name] == pytest.approx(values, rel=1e-7, abs=1e-9), name
    print(f"{how}, {served[1]}: {len(want)} results the same")
