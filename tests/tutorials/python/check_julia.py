# SPDX-License-Identifier: Apache-2.0
"""Run the commands of docs/tutorials/julia.md that are for Linux, with the programs of
examples/tutorials/julia, and compare what they print with the output shown there.

Run with pytest by CMakeLists.txt beside this file, with the tooling venv's interpreter. `python` is the
one of the environment that has the blasius wheel of python.wheel_build. Without Julia the test reports
Skipped.
"""

from __future__ import annotations

import importlib.util
import os
import re
import shutil
import subprocess
from pathlib import Path

import pytest
from check_tutorials import ROOT, TUTORIALS, load_state, shown
from wheel_check import child_env

COMMANDS = re.compile(r"^```sh\n(.*?)^```$", re.M | re.S)


@pytest.fixture
def commands(a):
    """Run the page's block of commands that begins like this, without its pip lines; returns both streams."""
    if not shutil.which("julia"):
        pytest.skip("BLASIUS_SKIP: no julia")
    for program in (ROOT / "examples" / "tutorials" / "julia").glob("*.jl"):
        shutil.copy(program, a.tmp)
    # The reader's virtual environment, where pip puts scipy-openblas64: here it is the tooling venv's.
    spec = importlib.util.find_spec("scipy_openblas64")
    assert spec, "the tooling venv has no scipy_openblas64: pip install scipy-openblas64"
    venv = a.tmp / "venv"
    venv.mkdir()
    (venv / "lib").symlink_to(Path(spec.origin).parents[1])
    path = f"{Path(load_state(Path(a.work))['python']).parent}{os.pathsep}{os.environ['PATH']}"
    env = child_env(BLASIUS_CONFIG="", PATH=path, VIRTUAL_ENV=str(venv), JULIA_LOAD_PATH="@stdlib")

    def call(begins: str) -> tuple[str, str]:
        (block,) = [b for b in COMMANDS.findall((TUTORIALS / "julia.md").read_text()) if b.startswith(begins)]
        block = re.sub(r"^pip install .*\n", "", block, flags=re.M)
        p = subprocess.run(["sh", "-ec", block], env=env, cwd=a.tmp, capture_output=True, text=True)
        print(block, p.stdout, p.stderr, sep="\n")
        assert p.returncode == 0, f"exit status {p.returncode}"
        return p.stdout, p.stderr
    return call


def last_line(log: str) -> str:
    """The last line of BLASius's log, with the folder of the library left out as on the page."""
    return re.sub(r"'/.*/", "'/.../", log.splitlines()[-1]) + "\n"


def test_julia(commands) -> None:
    """Julia alone, then on the Shipped baseline, then on the provider that the environment names."""
    table, ours, other = shown("julia.md")
    assert table == shown()[0], "not the table of the NumPy page"
    assert commands("julia smooth_curve.jl") == (table, "")
    for begins, expected in (("BLASIUS_LOG=info ", ours), ("pip install scipy-openblas64", other)):
        out, log = commands(begins)
        assert out == table and last_line(log) == expected
