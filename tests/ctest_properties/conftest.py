# SPDX-License-Identifier: Apache-2.0
"""Options of check_ctest_properties.py: the CTest and CMake of the build tree it reads."""


def pytest_addoption(parser):
    group = parser.getgroup("blasius ctest properties")
    group.addoption("--ctest", default="ctest", help="the ctest of the build tree (default: ctest)")
    group.addoption("--cmake", default="cmake", help="the cmake of the build tree (default: cmake)")
    group.addoption("--build-dir", required=True, help="the build tree whose tests are checked")
