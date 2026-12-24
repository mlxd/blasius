# SPDX-License-Identifier: Apache-2.0
"""Options of wheel_route.py, as tests/python/CMakeLists.txt passes them (python.consumers_*)."""

from types import SimpleNamespace

import pytest


def pytest_addoption(parser):
    group = parser.getgroup("blasius consumers wheel route")
    group.addoption("--state", required=True, help="the python.wheel_build state file (abi3.json)")
    group.addoption("--work", required=True, help="work directory shared by the tests (their CTest fixtures)")
    group.addoption("--cxx", default="c++", help="C++ compiler (default: c++)")
    group.addoption("--readelf", default="readelf", help="readelf (default: readelf)")
    group.addoption("--compare", default="", help="independent LP64 provider for the optional comparison")
    group.addoption("--lgpl-deps", default="warn", help="the build's BLASIUS_LGPL_DEPS (refuse skips numpy)")


@pytest.fixture(scope="session")
def a(request) -> SimpleNamespace:
    """The options, as the attributes the checks read (a.state, a.work, ...)."""
    get = request.config.getoption
    return SimpleNamespace(state=get("--state"), work=get("--work"), cxx=get("--cxx"), readelf=get("--readelf"),
                           compare=get("--compare"), lgpl_deps=get("--lgpl-deps"))
