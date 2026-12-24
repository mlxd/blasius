# SPDX-License-Identifier: Apache-2.0
"""ARPACK, a library that calls LAPACK by its Fortran names, built on BLASius.

arpack-ng (BSD) is built unchanged, as a shared library with its own CMake files, against
libblasius_fortran.a (or fortran64) and libblasius in place of a BLAS and a LAPACK. Its tests and
examples then run through dispatch. Give the release archive; the test downloads nothing:

  curl -LO https://github.com/opencollab/arpack-ng/archive/refs/tags/3.9.1.tar.gz
  cmake --preset default -DBLASIUS_TEST_ARPACK=$PWD/3.9.1.tar.gz
"""

import hashlib
import re
import tarfile
from pathlib import Path

import links
import pytest

SHA256 = "f6641deb07fa69165b7815de9008af3ea47eb39b2bb97521fbf74c97aba6e844"


def test_arpack_runs_its_tests_through_blasius(request):
    archive = request.config.getoption("--arpack")
    if not archive or not Path(archive).is_file():
        pytest.skip(f"{links.SKIP_TAG}: no arpack-ng archive ({archive or 'set BLASIUS_TEST_ARPACK'})")
    assert hashlib.sha256(Path(archive).read_bytes()).hexdigest() == SHA256, f"{archive} is not arpack-ng 3.9.1"
    o = links.options(request)
    with tarfile.open(archive) as tf:
        tf.extractall(o["work"], filter="data")
    source, = (p for p in o["work"].iterdir() if p.is_dir())
    build = o["work"] / "build"
    libs = f"{o['fortran_names']};{o['blasius']}"
    links.run(["cmake", "-S", source, "-B", build, f"-DCMAKE_Fortran_COMPILER={o['fc']}", "-DCMAKE_BUILD_TYPE=Release",
               f"-DBLAS_LIBRARIES={libs}", f"-DLAPACK_LIBRARIES={libs}", "-DEXAMPLES=ON", "-DTESTS=ON",
               f"-DINTERFACE64={'ON' if o['width'] == 'ilp64' else 'OFF'}"])
    links.run(["cmake", "--build", build, "-j", request.config.getoption("--jobs")])

    # Every BLAS and LAPACK call of the library is a BLASius entry point of the right width, and
    # none of the plain names is left to the loader or offered to another library.
    library, = (p for p in (build / "lib").glob("libarpack*.so*") if not p.is_symlink())
    symbols = links.run([o["nm"], "-D", library]).stdout
    tail = "_64_" if o["width"] == "ilp64" else "_"
    called = set(re.findall(rf"\bU blasius_([a-z0-9_]+?){tail}$", symbols, re.M))
    assert {"dgemv", "dlahqr", "dtrevc", "dsteqr", "dlamch"} <= called, symbols
    assert not re.search(r" (?:dgemv|dlahqr|dtrevc|dlamch)_(?:64_)?$", symbols, re.M), symbols

    log = links.run(["ctest", "--test-dir", build, "--output-on-failure", "--no-tests=error", "-V"],
                    env={**links.ENV, **links.choice(o)}).stdout
    links.assert_served(o, log)
    passed = re.search(r"100% tests passed(?:, 0 tests failed)? out of (\d+)", log)
    assert passed and int(passed[1]) >= 40, log[-3000:]
    print(f"libarpack calls {len(called)} routines; {passed[1]} of its tests pass")
