# SPDX-License-Identifier: Apache-2.0
"""Options of wheels_check.py, as tests/wheels/CMakeLists.txt passes them.

smoke.py, cibuildwheel's test-command, shares this directory and takes no
options, so --work and --blasius-version are checked by the fixture that needs
them rather than by the parser."""

from pathlib import Path
from types import SimpleNamespace

import pytest


def pytest_addoption(parser):
    group = parser.getgroup("blasius wheels")
    group.addoption("--src", default=str(Path(__file__).resolve().parents[2]),
                    help="repository root (default: this checkout)")
    group.addoption("--work", default="", help="work directory shared by the tests (their CTest fixtures)")
    group.addoption("--blasius-version", default="",
                    help="BLASius's version, PROJECT_VERSION (pytest owns --version)")
    group.addoption("--cc", default="cc", help="C compiler (default: cc)")
    group.addoption("--cxx", default="c++", help="C++ compiler (default: c++)")
    group.addoption("--readelf", default="readelf", help="readelf (default: readelf)")


@pytest.fixture(scope="session")
def a(request) -> SimpleNamespace:
    """The options, as the attributes the checks read (a.src, a.work, ...)."""
    get = request.config.getoption
    missing = [o for o in ("--work", "--blasius-version") if not get(o)]
    if missing:
        pytest.fail(f"wheels_check.py needs {' and '.join(missing)} (tests/wheels/CMakeLists.txt passes them)")
    return SimpleNamespace(src=get("--src"), work=get("--work"), version=get("--blasius-version"), cc=get("--cc"),
                           cxx=get("--cxx"), readelf=get("--readelf"), ref_lapack=get("--ref-lapack"))
