# SPDX-License-Identifier: Apache-2.0
"""Options of check_scipy.py, as tests/python/CMakeLists.txt passes them."""

import sys
from pathlib import Path


def pytest_addoption(parser):
    group = parser.getgroup("blasius sparse")
    group.addoption("--library", type=Path, required=True, help="the libblasius to load")
    group.addoption("--provider", help="the provider that must have served the products of 32-bit CSR matrices")
    group.addoption("--packages", type=Path, help="a directory with NumPy and SciPy, for a Python without them")


def pytest_configure(config):
    if packages := config.getoption("--packages"):
        sys.path.insert(0, str(packages))
