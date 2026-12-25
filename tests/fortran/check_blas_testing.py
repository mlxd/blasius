# SPDX-License-Identifier: Apache-2.0
"""Reference-LAPACK's BLAS/TESTING programs through BLASius, against a direct link.

The programs are the Fortran callers BLASius's plain names exist for: ?blat1, ?blat2 and ?blat3
call every BLAS routine by its Fortran name. Each one is compiled once and linked twice (links.py),
and the two outputs must be the same.

Two things differ from an ordinary run of the suite. The error-exit tests are off, because they
replace XERBLA, and a provider BLASius loads never sees the program's own (docs/API_FORTRAN.md, "Calling
from Fortran"). And the direct link takes ?gemmt where the program calls ?gemmtr, as BLASius does.
"""

import re

import links
import pytest

PROGRAMS = [f"{p}blat{level}" for level in (1, 2, 3) for p in "sdcz"]


@pytest.fixture(scope="module")
def o(request) -> dict:
    return links.options(request)


@pytest.mark.parametrize("program", PROGRAMS)
def test_same_output_as_a_direct_link(program, o, ref_lapack_dir):
    testing = ref_lapack_dir / "BLAS" / "TESTING"
    obj = o["work"] / f"{program}.o"
    # The level 1 programs fill a vector from RANDOM_NUMBER, which gfortran seeds anew in each run, and
    # print it with a failure: with numbers that are the same in both runs, only the library can differ.
    source = o["work"] / f"{program}.f"
    text, n = re.subn(r"CALL RANDOM_NUMBER\(WORK\(I\)\)", "WORK(I) = MOD(REAL(I)*0.618034, 1.0)",
                      (testing / source.name).read_text())
    assert n == program.endswith("1"), f"{program}.f: {n} calls of RANDOM_NUMBER"
    source.write_text(text)
    links.run([o["fc"], "-O1", "-w", *links.integer_flags(o["width"]), "-c", source, "-o", obj])
    through, straight, called = links.link_both(o, obj, program)

    data = None
    if not program.endswith("1"):
        data = (testing / f"{program}.in").read_text()
        data, n = re.subn(r"^T( +LOGICAL FLAG, T TO TEST ERROR EXITS)", r"F\1", data, flags=re.M)
        assert n == 1, f"{program}.in has no error-exit flag"
    want = links.output_of(o, straight, data, o["work"] / f"{program}.direct.run", links.ENV)
    got, log = links.split_log(links.output_of(o, through, data, o["work"] / f"{program}.blasius.run",
                                               {**links.ENV, **links.choice(o)}))
    links.assert_served(o, log)
    assert "PASS" in want, want
    assert got == want
    print(f"{program}: {len(called)} routines called, {len(want.splitlines())} lines the same, "
          f"{len(re.findall('FAIL|SUSPECT', want))} failures in both")
