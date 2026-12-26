#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""libblasius_gpu exports its C API and nothing else, and needs no CUDA library to load.

  python -I -B -m pytest check_library.py --library <build>/libblasius_gpu.so [--nm nm] [--readelf readelf]
"""

import re
import subprocess

import pytest


@pytest.fixture
def library(request):
    return request.config.getoption("--library")


def test_exports_are_the_header(request, library):
    out = subprocess.run([request.config.getoption("--nm"), "-D", "--defined-only", str(library)],
                         capture_output=True, text=True, check=True).stdout
    exported = sorted(line.split()[-1].split("@")[0] for line in out.splitlines())
    header = (request.config.getoption("--src") / "include" / "blasius" / "blasius_gpu.h").read_text()
    declared = sorted(re.findall(r"^BLASIUS_API .*?\b(blasius_gpu_\w+)\(", header, re.M))
    assert len(declared) == 16  # four calls for providers and contexts, and three routines in four datatypes
    assert exported == declared


def test_needs_neither_cuda_nor_libblasius(request, library):
    out = subprocess.run([request.config.getoption("--readelf"), "-d", str(library)],
                         capture_output=True, text=True, check=True).stdout
    needed = re.findall(r"\(NEEDED\).*\[(.*)\]", out)
    assert needed, out
    foreign = [n for n in needed if re.search(r"cuda|cublas|nvidia|blasius", n)]
    assert not foreign
