# SPDX-License-Identifier: Apache-2.0
"""Options of the tools/ci unit tests (cmake/Lint.cmake passes them to lint.codegen-untouched)."""

import sys
from pathlib import Path


def default_venv() -> Path:
    """The venv running pytest, which is the tooling venv when run as the docs say, else <repo>/.venv."""
    if sys.prefix != sys.base_prefix:
        return Path(sys.prefix)
    return Path(__file__).resolve().parents[2] / ".venv"


def pytest_addoption(parser):
    group = parser.getgroup("blasius tools")
    group.addoption("--venv", type=Path, default=default_venv(),
                    help="the tooling venv (default: the venv running pytest, else <repo>/.venv)")
    group.addoption("--generated", type=Path, default=None, metavar="DIR",
                    help="a build's generated sources, <build>/generated, to compare with a fresh run")
    group.addoption("--tool-python", default=sys.executable,
                    help="the Python that runs a tool under test, as the lint harness runs it "
                         "(default: this interpreter)")
