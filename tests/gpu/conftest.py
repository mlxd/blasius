# SPDX-License-Identifier: Apache-2.0
"""Options of the libblasius_gpu checks (tests/gpu/CMakeLists.txt)."""

from pathlib import Path


def pytest_addoption(parser):
    group = parser.getgroup("libblasius_gpu checks")
    group.addoption("--src", type=Path, default=Path(__file__).resolve().parents[2], help="repository root")
    group.addoption("--library", type=Path, help="the built libblasius_gpu")
    group.addoption("--nm", default="nm", help="nm")
    group.addoption("--readelf", default="readelf", help="readelf")
    group.addoption("--cxx", default="c++", help="the C++ compiler")
    group.addoption("--cuda-include", type=Path, help="the folder of a CUDA toolkit that has cublas_v2.h")
