# SPDX-License-Identifier: Apache-2.0
"""Options of the blasius-jax tests (CMakeLists.txt beside this file). It loads in the tooling venv and
in the environments of the JAX versions, so it needs nothing but pytest."""

from pathlib import Path

import pytest


def pytest_addoption(parser):
    group = parser.getgroup("blasius jax")
    group.addoption("--work", type=Path, help="work directory shared by the tests (their CTest fixtures)")
    group.addoption("--wheel-work", type=Path, help="work directory of python.wheel_build, which has the blasius wheel")
    group.addoption("--provider", help="the library built from provider.c")
    group.addoption("--readelf", default="readelf", help="readelf (default: readelf)")
    group.addoption("--other-python", default="", help="a Python for the JAX versions without wheels for this one")


@pytest.fixture
def option(request):
    return lambda name: request.config.getoption(name)
