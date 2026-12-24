#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""tools/gen_fortran_names.py: the table it makes from the real Reference-LAPACK, the
declaration forms it reads, and the sources it refuses.

Everything is written under pytest's tmp_path; the source tree is not touched.

  .venv/bin/python -B -m pytest tools/ci/test_gen_fortran_names.py [--ref-lapack DIR]
"""

import re
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import gen_fortran_names as gen  # noqa: E402

OUTPUTS = (gen.TABLE, gen.ROUTINES, gen.TRAMPOLINES)


def outputs(root: Path) -> dict[str, str]:
    return {str(p): (root / p).read_text() for p in OUTPUTS}


def routine(tmp_path: Path, name: str, text: str) -> gen.Routine:
    path = tmp_path / name
    path.write_text(text)
    return gen.routine_of(path)


def test_output_is_current_and_deterministic(tmp_path, ref_lapack_dir):
    runs = []
    for n in ("a", "b"):
        gen.generate(ref_lapack_dir, tmp_path / n)
        runs.append(outputs(tmp_path / n))
    assert runs[0] == runs[1], "two runs differ"
    assert runs[0] == outputs(ROOT), "regenerate with /usr/bin/python3 tools/gen_fortran_names.py"


def test_the_whole_reference_blas_and_lapack_are_there(ref_lapack_dir):
    sets = gen.read_sets(ref_lapack_dir)
    assert [(label, len(rows)) for label, rows in sets] == [("BLAS", 155), ("LAPACK", 1934)]
    rows = sets[0][1]
    result = {r.name: r.result for r in rows}
    assert result["dgemm"] == "SUBROUTINE"
    assert result["sdot"] == "REAL"
    assert result["snrm2"] == "REAL"            # free form, declared in the body
    assert result["dznrm2"] == "DOUBLE_PRECISION"
    assert result["zdotc"] == "DOUBLE_COMPLEX"
    assert result["cdotu"] == "COMPLEX"
    assert result["icamax"] == "INTEGER"
    assert result["lsame"] == "LOGICAL"
    assert {"xerbla", "xerbla_array", "scabs1", "zrotg", "cgemmtr"} <= result.keys()


def test_the_lapack_set(ref_lapack_dir):
    _blas, (_label, rows) = gen.read_sets(ref_lapack_dir)
    result = {r.name: r.result for r in rows}
    assert result["dgetrf"] == "SUBROUTINE"
    assert result["dgetrf2"] == "SUBROUTINE"          # RECURSIVE
    assert result["dsytrd_sb2st"] == "SUBROUTINE"     # a .F file with preprocessor lines
    assert result["zgedmdq"] == "SUBROUTINE"          # free form
    assert result["dladiv"] == "SUBROUTINE"           # in one file with its helpers
    assert result["dlamch"] == "DOUBLE_PRECISION"     # from INSTALL, as the next two
    assert result["second"] == "REAL"
    assert result["sroundup_lwork"] == "REAL"
    assert result["chla_transtype"] == "CHARACTER"
    # The functions fortran_stubs.cpp has to write, beside the four dot products.
    assert {n for n, r in result.items() if r in gen.TYPED} == {"cladiv", "zladiv"}
    # No XBLAS, deprecated or test-matrix routine, no helper, no module.
    assert not result.keys() & {"dgesvxx", "dla_gerfsx_extended", "dla_lin_berr", "dgegs", "dgeqpf", "dlatms", "dlagge",
                                "dlamc3", "dladiv1", "la_constants", "la_xisnan"}


def test_every_routine_has_one_entry_point(ref_lapack_dir):
    rows = [r for _label, rs in gen.read_sets(ref_lapack_dir) for r in rs]
    text = (ROOT / gen.TRAMPOLINES).read_text()
    for i, r in enumerate(rows):
        row = f"    blasius_fortran_entry {r.name}, {i}\n"
        assert (row in text) == (r.result not in gen.TYPED), r


def reference_info(path: Path, name: str) -> int:
    """Which argument the output INFO is, by a reading of the source that shares nothing with the
    generator's: the declaration's parentheses in the raw text, and the direction in the
    documentation comment, which writes `\\param[out] INFO` for an output."""
    text = path.read_text(encoding="latin-1")
    if not re.search(r"\\param\[out\]\s+INFO\b", text):
        return 0
    code = "\n".join(line for line in text.splitlines() if line[:1] not in ("*", "!"))
    declared = re.search(rf"\bSUBROUTINE\s+{name}\s*\((.*?)\)", code, re.IGNORECASE | re.DOTALL)
    # A name is a letter and then letters, digits or `_`; a continuation mark is none of these, or a
    # digit alone.
    arguments = re.findall(r"\b[A-Za-z]\w*", declared.group(1))
    return [a.upper() for a in arguments].index("INFO") + 1


def test_the_info_position_of_every_routine(ref_lapack_dir):
    files = {p.stem.lower(): p for d in ("SRC", "BLAS/SRC") for p in gen.sources(ref_lapack_dir / d)}
    files |= {name: ref_lapack_dir / "INSTALL" / file for name, file in gen.INSTALL.items()}
    committed = dict(re.findall(r'\{\.name = "(\w+)",.*? \.info = (\d+),', (ROOT / gen.ROUTINES).read_text()))
    assert len(committed) == 155 + 1934
    assert {n: int(i) for n, i in committed.items()} == {n: reference_info(files[n], n) for n in committed}
    # What the reference has: 1522 of the LAPACK subroutines and none of the BLAS, from the 3rd
    # argument to the 35th.
    positions = [int(i) for i in committed.values() if i != "0"]
    assert (len(positions), len(set(positions)), min(positions), max(positions)) == (1522, 32, 3, 35)
    # An error handler is told INFO, which its caller may keep in read-only memory.
    assert committed["xerbla"] == committed["xerbla_array"] == "0"


@pytest.mark.parametrize(("name", "text", "want"), [
    ("dfoo.f", "      SUBROUTINE DFOO( N, A,\n     $                 INFO )\n      INTEGER INFO\n      END\n", 3),
    ("dfoo.f90", "subroutine DFOO( n, &\n   info ) ! last\nend subroutine\n", 2),
    ("dfoo.f", "      SUBROUTINE DFOO( N, INFOT )\n      END\n", 0),
    ("dfoo.f", "      SUBROUTINE DFOO()\n      END\n", 0),
    ("xerbla.f", "      SUBROUTINE XERBLA( SRNAME, INFO )\n      END\n", 0),
])
def test_the_info_position_of_a_declaration(tmp_path, name, text, want):
    assert routine(tmp_path, name, text).info == want


@pytest.mark.parametrize(("name", "text", "want"), [
    ("dfoo.f", "* a comment\n      SUBROUTINE DFOO(A,\n     +                B)\n      END SUBROUTINE DFOO\n", "SUBROUTINE"),
    ("zfoo.f", "      COMPLEX*16   FUNCTION ZFOO( N )\n      END\n", "DOUBLE_COMPLEX"),
    ("dfoo.f", "      RECURSIVE SUBROUTINE DFOO( N )\n      END\n", "SUBROUTINE"),
    ("dfoo.F", "#if defined(_OPENMP)\n      use omp_lib\n#endif\n      SUBROUTINE DFOO( N )\n      END\n", "SUBROUTINE"),
    ("dfoo.f", "      CHARACTER*1 FUNCTION DFOO( N )\n      END\n", "CHARACTER"),
    ("dladiv.f", "      SUBROUTINE DLADIV( A )\n      END\n      SUBROUTINE DLADIV1( A )\n      END\n", "SUBROUTINE"),
    ("dfoo.f", "      DOUBLE PRECISION FUNCTION DFOO( N )\n      END FUNCTION\n", "DOUBLE_PRECISION"),
    ("sfoo.f90", "function SFOO( n, &\n   & x ) ! why\n   integer, parameter :: wp = kind(1.e0)\n   real(wp) :: SFOO\nend function\n",
     "REAL"),
])
def test_declaration_forms(tmp_path, name, text, want):
    assert routine(tmp_path, name, text) == (Path(name).stem, want, 0)


@pytest.mark.parametrize(("name", "text", "why"), [
    ("dfoo.f", "      SUBROUTINE DBAR( N )\n      END\n", "not the routine"),
    ("dfoo.f", "      SUBROUTINE DFOO( N )\n      END\n      SUBROUTINE DBAR( N )\n      END\n", "2 routines"),
    ("dfoo.f", "      INTEGER N\n      END\n", "0 routines"),
    ("dfoo.f", "      SUBROUTINE DFOO( INFO, N )\n      END\n", "INFO is not the last"),
    ("dfoo.f", "      INTEGER*8 FUNCTION DFOO( N )\n      END\n", "unknown result type"),
    ("dfoo.f90", "function DFOO( n )\n   integer :: n\nend function\n", "was not found"),
])
def test_an_unknown_shape_fails(tmp_path, name, text, why):
    with pytest.raises(gen.GenError, match=why):
        routine(tmp_path, name, text)
