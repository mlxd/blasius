#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""What BLASius states about cuBLAS's ABI is what the vendor's header says.

libblasius_gpu builds without a CUDA toolkit, from its own description of
cuBLAS (src/gpu/cublas.hpp). Where a toolkit is installed, this compiles
vendor_abi.cpp, whose static assertions compare the two, and compiles it once
more with a wrong integer type to see that the comparison can fail.

  python -I -B -m pytest check_vendor_abi.py --cuda-include /opt/cuda/include [--cxx g++]
"""

import subprocess

import pytest


@pytest.fixture
def compile_check(request):
    """Compile vendor_abi.cpp, with extra arguments; the finished process."""
    option = request.config.getoption
    src, cuda = option("--src"), option("--cuda-include")
    if cuda is None or not (cuda / "cublas_v2.h").is_file():
        pytest.skip(f"BLASIUS_SKIP: no cublas_v2.h in {cuda}; name a CUDA toolkit's headers with -DBLASIUS_TEST_CUDA_INCLUDE=<folder>")

    def run(*extra):
        return subprocess.run(
            [option("--cxx"), "-std=c++20", "-fsyntax-only", f"-I{src / 'include'}", f"-I{src / 'src' / 'gpu'}", "-isystem", str(cuda),
             *extra, str(src / "tests" / "gpu" / "vendor_abi.cpp")],
            capture_output=True, text=True)

    return run


def test_matches_the_vendor_header(compile_check):
    done = compile_check()
    assert done.returncode == 0, done.stderr


def test_a_wrong_signature_is_caught(compile_check):
    done = compile_check("-DWIDE_INDEX=int")
    assert done.returncode != 0
    # One per routine and datatype: gemm, trsm and gemv for s, d, c and z.
    assert done.stderr.count("static assertion failed") == 12, done.stderr
