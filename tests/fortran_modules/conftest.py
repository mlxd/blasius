# SPDX-License-Identifier: Apache-2.0
"""Options of check_modules.py, as tests/CMakeLists.txt passes them."""

from pathlib import Path


def pytest_addoption(parser):
    group = parser.getgroup("blasius fortran modules")
    group.addoption("--fc", required=True, help="Fortran compiler: gfortran or flang, by name or path")
    group.addoption("--route", required=True, choices=("installed", "subdirectory"), help="how the project gets BLASius")
    group.addoption("--main-build", type=Path, help="the BLASius build to install (route installed)")
    group.addoption("--baseline", type=Path, required=True, help="the directory of the Shipped baseline's two libraries")
    group.addoption("--configure", action="append", default=[], help="a configure argument for BLASius (route subdirectory)")
    group.addoption("--names", choices=("ON", "OFF"), default="ON", help="whether libblasius has the Fortran names")
    group.addoption("--work", type=Path, required=True, help="scratch directory, emptied first")
