# SPDX-License-Identifier: Apache-2.0
"""Options of audit_wheel.py (tests/shims_check.cmake, wheel mode)."""

from pathlib import Path


def pytest_addoption(parser):
    group = parser.getgroup("blasius shims audit")
    group.addoption("--auditwheel", default="auditwheel", help="the auditwheel executable (default: auditwheel)")
    group.addoption("--libdir", type=Path, required=True, help="a wheel-layout library directory")
    group.addoption("--work", type=Path, required=True, help="scratch directory, emptied first")
