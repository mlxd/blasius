# SPDX-License-Identifier: Apache-2.0
"""Options of the `python` label's tests (tests/python/CMakeLists.txt).

wheel_check.py runs in the tooling venv; bindings_check.py,
threadpoolctl_check.py and doctest_check.py run in the venv of an installed
wheel, one node per process, started by wheel_check.py. This file loads in both
interpreters, so it needs nothing but pytest.
"""

from pathlib import Path
from types import SimpleNamespace

import pytest


def pytest_addoption(parser):
    group = parser.getgroup("blasius python")
    group.addoption("--src", default=str(Path(__file__).resolve().parents[2]),
                    help="repository root (default: this checkout)")
    group.addoption("--work", default="", help="work directory shared by the tests (their CTest fixtures)")
    group.addoption("--blasius-version", default="", help="BLASius's version, PROJECT_VERSION (pytest owns --version)")
    group.addoption("--baseline-dir", default="", help="a prebuilt Shipped baseline for the wheel build")
    group.addoption("--cc", default="cc", help="C compiler (default: cc)")
    group.addoption("--cxx", default="c++", help="C++ compiler (default: c++)")
    group.addoption("--readelf", default="readelf", help="readelf (default: readelf)")
    group.addoption("--ft-python", default="", help="a free-threaded CPython, for the free-threaded wheel")
    group.addoption("--kind", default="abi3", choices=["abi3", "ft"], help="which wheel's venv a case runs in")
    group.addoption("--fixture", action="append", default=[],
                    help="name=path of a fixture provider, or name=value (duration); repeatable")
    group.addoption("--tpc", default="none", help="the threadpoolctl version under test, or none")
    group.addoption("--lgpl-deps", default="warn", help="the build's BLASIUS_LGPL_DEPS (refuse skips NumPy)")
    group.addoption("--markdown", action="append", default=[],
                    help="doctest_check.py: check only these Markdown files")


@pytest.fixture(scope="session")
def a(request) -> SimpleNamespace:
    """The options, as the attributes the checks read (a.src, a.work, ...)."""
    get = request.config.getoption
    return SimpleNamespace(src=get("--src"), work=get("--work"), version=get("--blasius-version"),
                           baseline_dir=get("--baseline-dir"), cc=get("--cc"), cxx=get("--cxx"),
                           readelf=get("--readelf"), ft_python=get("--ft-python"), kind=get("--kind"),
                           ref_lapack=get("--ref-lapack"), fixture=get("--fixture"), tpc=get("--tpc"),
                           lgpl_deps=get("--lgpl-deps"), markdown=get("--markdown"))


@pytest.fixture(scope="session")
def fx(request) -> dict[str, str]:
    """The --fixture name=path pairs."""
    return dict(f.split("=", 1) for f in request.config.getoption("--fixture"))
