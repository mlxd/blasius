# SPDX-License-Identifier: Apache-2.0
"""Options and fixtures of the public-header checks (tests/CMakeLists.txt).

CTest runs each check_*.py here with pytest, for one compiler and language:

  python -I -B -m pytest check_header_matrix.py --cc gcc --lang c --src <repo> --generated <build>/generated --work <dir>

When every test of a run is skipped (the compiler is not installed), pytest
exits 77, the tests' CTest SKIP_RETURN_CODE.
"""

import re
from pathlib import Path

import pytest

SKIP_RETURN_CODE = 77


def pytest_addoption(parser):
    group = parser.getgroup("blasius header checks")
    group.addoption("--cc", default="gcc", help="compiler family or executable (default: gcc)")
    group.addoption("--lang", choices=("c", "c++"), default="c", help="language (default: c)")
    group.addoption("--src", type=Path, default=Path(__file__).resolve().parents[2],
                    help="repository root (default: this checkout)")
    group.addoption("--generated", type=Path, default=None, help="the build's generated sources, <build>/generated")
    group.addoption("--work", type=Path, default=None, help="scratch directory (default: a pytest tmp_path)")
    group.addoption("--nm", default="nm", help="nm for the undefined-symbol checks (default: nm)")


@pytest.fixture(scope="session")
def src(request) -> Path:
    return request.config.getoption("--src")


@pytest.fixture(scope="session")
def includes(request, src) -> list[str]:
    """The -I flags of the public headers: the source tree's, and the tables they name beside them."""
    generated = request.config.getoption("--generated")
    if generated is None:
        pytest.fail("name the build's generated sources: --generated <build>/generated")
    return [f"-I{d}" for d in (src / "include", generated / "include", generated / "include" / "blasius")]


@pytest.fixture(scope="session")
def lang(request) -> str:
    return request.config.getoption("--lang")


@pytest.fixture(scope="session")
def cc(request) -> str:
    return request.config.getoption("--cc")


@pytest.fixture(scope="session")
def nm(request) -> str:
    return request.config.getoption("--nm")


@pytest.fixture(scope="session")
def work(request, tmp_path_factory) -> Path:
    path = request.config.getoption("--work") or tmp_path_factory.mktemp("work")
    path.mkdir(parents=True, exist_ok=True)
    return path


@pytest.fixture
def scratch(work, request) -> Path:
    """A directory of this test's own under the work directory."""
    path = work / re.sub(r"[^\w.+-]+", "_", request.node.name)
    path.mkdir(parents=True, exist_ok=True)
    return path


def pytest_sessionfinish(session, exitstatus):
    """Exit 77 when tests ran and every one was skipped."""
    stats = session.config.pluginmanager.get_plugin("terminalreporter").stats
    if exitstatus == 0 and stats.get("skipped") and not stats.get("passed"):
        session.exitstatus = SKIP_RETURN_CODE
