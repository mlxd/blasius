# SPDX-License-Identifier: Apache-2.0
"""Options of the tutorials' Python tests (CMakeLists.txt beside this file)."""

from pathlib import Path
from types import SimpleNamespace

import pytest


def pytest_addoption(parser):
    group = parser.getgroup("blasius tutorials")
    group.addoption("--work", help="work directory of python.wheel_build and python.dropin_install")
    group.addoption("--python", help="check_frameworks.py: the interpreter of an environment with JAX or PyTorch")
    group.addoption("--provider", help="check_frameworks.py: the library built from tests/addons/jax/provider.c")


@pytest.fixture
def a(request, tmp_path) -> SimpleNamespace:
    """The options, and an empty directory to run a program in."""
    get = request.config.getoption
    return SimpleNamespace(work=get("--work"), python=get("--python"), provider=get("--provider"),
                           torch=Path(get("--work")) / "torch", tmp=tmp_path)
