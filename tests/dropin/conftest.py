# SPDX-License-Identifier: Apache-2.0
"""Options of the drop-in libraries' checks (tests/dropin/CMakeLists.txt)."""

from pathlib import Path


def pytest_addoption(parser):
    group = parser.getgroup("blasius dropin")
    group.addoption("--nm", default="nm", help="nm for the library's architecture (default: nm)")
    group.addoption("--library", type=Path, help="the drop-in library")
    group.addoption("--sets", help="the tables it has the names of: BLAS, CBLAS, LAPACK, LAPACKE; comma-separated")
    group.addoption("--prefix", default="", help="what its names begin with")
    group.addoption("--c-suffix", default="", help="what its CBLAS and LAPACKE names end with")
    group.addoption("--fortran-suffix", default="_", help="what its Fortran names end with")
    group.addoption("--tables", type=Path, action="append",
                    help="a directory of .inc tables; twice, for the generated ones and the source tree's")
    group.addoption("--program", choices=("numpy", "octave", "julia"), help="check_programs.py: what to run")
    group.addoption("--exe", help="check_programs.py: its command, python3 for numpy (skips when absent)")
    group.addoption("--dropin", type=Path, help="the directory of libblas.so.3 and the others")
    for width in ("lp64", "ilp64"):
        group.addoption(f"--openblas-{width}", default="",
                        help=f"an {width.upper()} OpenBLAS with plain names, as a second provider (skips when absent)")
