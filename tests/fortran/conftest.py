# SPDX-License-Identifier: Apache-2.0
"""Options of the programs' checks (links.py), as tests/fortran/CMakeLists.txt passes them."""

from pathlib import Path


def pytest_addoption(parser):
    group = parser.getgroup("blasius fortran")
    group.addoption("--fc", default="", help="Fortran compiler: gfortran or flang, by name or path")
    group.addoption("--objcopy", default="objcopy", help="objcopy (default: objcopy)")
    group.addoption("--nm", default="nm", help="nm (default: nm)")
    group.addoption("--cc", default="cc", help="C compiler, to link with -r (default: cc)")
    group.addoption("--ar", default="ar", help="ar (default: ar)")
    group.addoption("--emulator", default="", help="command that runs a cross-compiled program, e.g. 'qemu-aarch64-static -L <sysroot>'")
    group.addoption("--width", required=True, choices=("lp64", "ilp64"), help="INTEGER width")
    group.addoption("--provider", choices=("baseline", "openblas", "mkl", "reference", "accelerate"),
                    help="the Active provider; reference: a shared library of the reference BLAS and LAPACK, with no C names")
    group.addoption("--provider-lib", default="", help="its library; for mkl, libmkl_rt (skips when absent)")
    group.addoption("--baseline-lib", default="", help="the Shipped baseline of that width, for what accelerate lacks")
    group.addoption("--blasius", type=Path, help="libblasius.so")
    group.addoption("--fortran-names", type=Path, help="libblasius_fortran.a, or libblasius_fortran64.a for ilp64")
    group.addoption("--signatures", type=Path, help="the build's generated/fortran_signatures.inc, for the direct link on macOS")
    group.addoption("--dropin", type=Path, help="link with the drop-in libraries of this directory (libblas.so.3), not --fortran-names")
    group.addoption("--work", type=Path, help="scratch directory, emptied first")
    group.addoption("--programs", type=Path, help="check_lapack_testing.py: the directory of the compiled drivers")
    group.addoption("--drivers", help="check_lapack_testing.py: the drivers to run, comma-separated")
    group.addoption("--jobs", type=int, default=1, help="check_lapack_testing.py -k build: compilations at a time")
    group.addoption("--arpack", default="", help="check_arpack.py: the arpack-ng release archive (skips when absent)")
