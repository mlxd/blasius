# SPDX-License-Identifier: Apache-2.0
"""The one pytest option that tests in several directories share.

It loads for every Python test here, some of which run in the venv of an
installed wheel, so it needs nothing but pytest.
"""

import sys
from pathlib import Path

import pytest


def pytest_addoption(parser):
    group = parser.getgroup("blasius")
    group.addoption("--ref-lapack", type=Path, default=None, metavar="DIR",
                    help="Reference-LAPACK source tree; CTest passes the one CMake fetched "
                         "(default: tools/ref_lapack.py's cache, downloaded on first use)")


@pytest.fixture(scope="session")
def ref_lapack_dir(request) -> Path:
    """The directory holding netlib's BLAS/, CBLAS/, INSTALL/, LAPACKE/ and SRC/."""
    sys.path.insert(0, str(Path(__file__).resolve().parent / "tools"))
    import ref_lapack
    return ref_lapack.resolve(request.config.getoption("--ref-lapack"))
