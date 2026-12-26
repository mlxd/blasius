# SPDX-License-Identifier: Apache-2.0
"""Options and fixtures of the tests of the C, C++, Fortran and Rust tutorials.

The second provider is a copy of the Shipped baseline under another path, so no test needs a library
that a machine may lack.
"""

import importlib.util
import json
import os
import shutil
import sys
from pathlib import Path

import pytest
from page import commands, python_for_installed
from programs import run

SUFFIX = ".dylib" if sys.platform == "darwin" else ".so"


def pytest_addoption(parser):
    group = parser.getgroup("blasius native tutorials")
    group.addoption("--main-build", type=Path, required=True, help="the BLASius build to install")
    group.addoption("--baseline", type=Path, required=True, help="the directory of the Shipped baseline's libraries")
    group.addoption("--work", type=Path, required=True, help="scratch directory; kept for cargo's crates, emptied for the rest")
    group.addoption("--cc", default="cc", help="C compiler")
    group.addoption("--cxx", default="c++", help="C++ compiler")
    group.addoption("--fc", default="flang", help="Fortran compiler")
    group.addoption("--cargo", default="cargo", help="cargo, for the Rust program")
    group.addoption("--wheel-state", type=Path, help="the python.wheel_build state file (abi3.json)")


@pytest.fixture(scope="session")
def env() -> dict[str, str]:
    """This environment without settings for BLASius, and with one thread for each library."""
    drop = ("BLASIUS_", "PKG_CONFIG", "PYTHON")
    return {k: v for k, v in os.environ.items() if not k.startswith(drop)} | {
        "BLASIUS_CONFIG": "", "OPENBLAS_NUM_THREADS": "1", "OMP_NUM_THREADS": "1"}


@pytest.fixture(scope="session")
def work(request) -> Path:
    path = request.config.getoption("--work").resolve()
    path.mkdir(parents=True, exist_ok=True)
    return path


@pytest.fixture(scope="session")
def prefix(request, work) -> Path:
    """An installed BLASius."""
    path = work / "prefix"
    shutil.rmtree(path, ignore_errors=True)
    run(["cmake", "--install", request.config.getoption("--main-build"), "--prefix", path])
    return path


@pytest.fixture(scope="session")
def second(request, work) -> tuple[str, Path]:
    """A provider that is not the Shipped baseline: its Provider spec, and its library."""
    library = work / f"second{SUFFIX}"
    shutil.copy2(request.config.getoption("--baseline") / f"libblasius_openblas_lp64{SUFFIX}", library)
    return f"{library},prefix=blasius_lp64_", library


@pytest.fixture(scope="session")
def scipy_openblas() -> Path:
    """The package that the pages install as a second library, from the tooling venv."""
    spec = importlib.util.find_spec("scipy_openblas32")
    if spec is None:
        pytest.skip(f"BLASIUS_SKIP: {sys.prefix} has no scipy-openblas32; pip install it there")
    return Path(spec.origin).parent


@pytest.fixture
def reader(request, tmp_path, prefix, scipy_openblas) -> tuple[Path, Path]:
    """An empty folder to follow a page in, and one with its commands, on an installed BLASius."""
    get = request.config.getoption
    folder = tmp_path / "reader"
    folder.mkdir()
    return folder, commands(tmp_path / "bin", {
        "python": python_for_installed(tmp_path / "python", prefix),
        "cc": [get("--cc")], "c++": [get("--cxx")], "flang": [get("--fc")]})


@pytest.fixture(scope="session")
def wheel(request) -> dict[str, str]:
    """What python.wheel_build left: `wheel`, the file, and `python`, of an environment that has it."""
    path = request.config.getoption("--wheel-state")
    assert path and path.exists(), f"{path} is missing: python.wheel_build made no wheel; it needs the tooling venv (tools/ci/bootstrap.py)"
    return json.loads(path.read_text())


@pytest.fixture(scope="session")
def unpacked(work, wheel) -> Path:
    """The wheel's `blasius` folder, unpacked as the zip file it is."""
    path = work / "unpacked"
    shutil.rmtree(path, ignore_errors=True)
    shutil.unpack_archive(wheel["wheel"], path, "zip")
    return path / "blasius"


@pytest.fixture
def no_python(tmp_path, env) -> tuple[dict[str, str], Path]:
    """An environment where every usual name of Python fails, and the file that records each try."""
    record = tmp_path / "python-was-run"
    folder = tmp_path / "bin"
    folder.mkdir()
    for name in ("python", "python2", "python3", *(f"python3.{minor}" for minor in range(9, 20))):
        script = folder / name
        script.write_text(f'#!/bin/sh\necho "$0 $*" >> "{record}"\necho "this test allows no Python" >&2\nexit 97\n')
        script.chmod(0o755)
    return env | {"PATH": f"{folder}{os.pathsep}{env['PATH']}"}, record
