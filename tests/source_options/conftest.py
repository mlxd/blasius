# SPDX-License-Identifier: Apache-2.0
"""Options of test_source_options.py (tests/CMakeLists.txt passes them)."""


def pytest_addoption(parser):
    parser.getgroup("blasius source options").addoption("--cmake", default="cmake", help="cmake (default: cmake)")
