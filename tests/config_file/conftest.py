# SPDX-License-Identifier: Apache-2.0
"""Options of the configuration file's check (tests/config_file/CMakeLists.txt)."""

from pathlib import Path


def pytest_addoption(parser):
    group = parser.getgroup("blasius config file")
    group.addoption("--program", type=Path, help="config_file_program (program.c)")
    group.addoption("--recorder", type=Path, help="the library that prints the files a program opens (record_opens.cpp)")
    group.addoption("--src", type=Path, help="the source tree")
    group.addoption("--build", type=Path, help="the build tree, to install from")
    group.addoption("--work", type=Path, help="scratch directory, emptied first")
    group.addoption("--libdir", default="lib", help="CMAKE_INSTALL_LIBDIR")
    group.addoption("--cc", help="the C compiler, for the second build")
    group.addoption("--cxx", help="the C++ compiler, for the second build")
