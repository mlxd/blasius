#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""tools/gen_fortran_modules.py: the four modules it makes, the declarations it reads, and
the C declarations it refuses. The modules are compiled and run by tests/fortran_modules/.

Everything is written under pytest's tmp_path; the source tree is not touched.

  .venv/bin/python -B -m pytest tools/ci/test_gen_fortran_modules.py [--ref-lapack DIR]
"""

import re
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import gen_fortran_modules as gen  # noqa: E402
import gen_fortran_names as names  # noqa: E402
import gen_lapacke_adapter as adapter  # noqa: E402
import generate_sources  # noqa: E402


def joined(text: str) -> str:
    """The module with its continuation lines joined."""
    return re.sub(r"&\n\s*", "", text)


@pytest.fixture(scope="module")
def modules(tmp_path_factory, ref_lapack_dir) -> dict[str, str]:
    out = tmp_path_factory.mktemp("modules")
    generate_sources.generate(out, ref_lapack_dir)
    return {name: (out / gen.OUT / f"{name}.f90").read_text() for name in gen.MODULES}


def test_every_line_fits_the_standard(modules):
    for name, text in modules.items():
        assert text.isascii(), name
        assert max(map(len, text.splitlines())) <= 132, name


def test_the_constants_are_those_of_the_c_headers(modules):
    """Every enumerator of the headers the module covers, read again with a rule of its own."""
    found = dict(re.findall(r"^  integer, parameter, public :: (BLASIUS_\w+) = (-?\d+)$", modules["blasius_config"], re.M))
    expected = {}
    for stem in gen.HEADERS:
        text = (ROOT / f"include/blasius/{stem}.h").read_text().split("\n#else\n")[-1]
        text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
        expected |= {n: str(int(v, 0)) for n, v in re.findall(r"\b(BLASIUS_[A-Z0-9_]+)\s*=\s*(-?\w+)", text)}
    assert found == expected
    assert found["BLASIUS_DENSE_ILP64"] == "1"
    assert found["BLASIUS_LAPACK_INFO_UNSERVED"] == str(-0x42530001)


def test_every_setter_is_offered_or_left_out_on_purpose(modules):
    text = (ROOT / "include/blasius/blasius_config.h").read_text()
    setters = set(re.findall(r"^BLASIUS_API blasius_status (blasius_(?:set|default)_\w+)\(", text, re.M))
    offered = set(re.findall(r"^  subroutine (blasius_\w+)\(", modules["blasius_config"], re.M))
    assert setters - offered == {"blasius_set_log_sink", "blasius_default_log_sink"}
    assert setters - offered <= set(gen.LEFT_OUT)


def test_a_new_function_of_an_unknown_shape_is_refused():
    f = gen.Function("blasius_new", "blasius_status", [("double", "x")], "")
    with pytest.raises(gen.GenError, match="blasius_new"):
        gen.config_procedure(f, set())


def test_each_width_has_the_whole_table(modules):
    table = re.findall(r"^BL_FORTRAN\(\w+, (\w+)\)$", (ROOT / names.TABLE).read_text(), re.M)
    for module, tail in (("blasius_lp64", ""), ("blasius_ilp64", "_64")):
        renamed = re.findall(r"\b(\w+) => (blasius_\w+)", modules[module])
        assert renamed == [(n, f"blasius_{n}{tail}") for n in table]


def arguments_of(module: str) -> dict[str, list[str]]:
    """Per external name, the type of each argument as the interface declares it."""
    out = {}
    pattern = r"^    (?:subroutine|function) blasius_(\w+?)(?:_64)?\(([^)]*)\)([^\n]*)\n(.*?)^    end "
    for m in re.finditer(pattern, joined(module), re.M | re.S):
        types = {}
        for kind, attrs, items in re.findall(r"^      (\w+(?:\([^)]*\))?)(, external)? :: (.*)$", m[4], re.M):
            for item in re.findall(r"\w+(?:\(\*\))?", items):
                types[item.removesuffix("(*)")] = "procedure" if attrs else kind
        out[m[1]] = [types[a] for a in re.findall(r"\w+", m[2])]
    return out


def test_the_arguments_agree_with_lapack_h(modules, ref_lapack_dir):
    """netlib's C prototypes of the same routines are a second source for what the parser read."""
    c_type = {"lapack_int": "integer(ik)", "lapack_logical": "logical(lk)", "float": "real(sp)", "double": "real(dp)",
              "lapack_complex_float": "complex(sp)", "lapack_complex_double": "complex(dp)", "char": "character(len=1)"}
    ours, compared = arguments_of(modules["blasius_lp64"]), 0
    for _macro, routine, _ret, params in adapter.parse_lapack_h(ref_lapack_dir / "LAPACKE"):
        # lapack.h also has routines the table leaves out: deprecated ones, and those needing XBLAS.
        if routine not in ours:
            continue
        params = [p for p in params if p != "FORTRAN_STRLEN"]  # a hidden length is no Fortran argument
        theirs = ["procedure" if "SELECT" in p else c_type[p.replace("const", "").replace("*", "").strip()] for p in params]
        assert ours[routine][:len(theirs)] == theirs, routine
        assert len(ours[routine]) == len(theirs), routine
        compared += 1
    assert compared > 1100


@pytest.mark.parametrize(("source", "expected"), [
    ("      SUBROUTINE DX( N, A, C )\n      INTEGER N\n      DOUBLE PRECISION A( MAX( 1, N ), * )\n      CHARACTER*(*) C\n      END\n",
     [("n", "integer(ik)", False), ("a", "real(dp)", True), ("c", "character(len=*)", False)]),
    ("      SUBROUTINE DX( F, N )\n      INTEGER, INTENT( IN ) :: N\n      LOGICAL F\n      EXTERNAL F\n      END\n",
     [("f", "logical(lk), external", False), ("n", "integer(ik)", False)]),
    ("      SUBROUTINE DX( F, A, B )\n      LOGICAL, EXTERNAL :: F\n      REAL, DIMENSION( 0:* ), INTENT( IN ) :: A\n"
     "      REAL B( 0:3, * )\n      REAL, ALLOCATABLE :: W( : )\n      REAL, PARAMETER :: ONE = 1.0E+0\n      END\n",
     [("f", "logical(lk), external", False), ("a", "real(sp)", True), ("b", "real(sp)", True)]),
])
def test_declarations(tmp_path, source, expected):
    path = tmp_path / "dx.f"
    path.write_text(source)
    assert gen.arguments(path, "dx") == expected


def test_an_undeclared_argument_is_refused(tmp_path):
    path = tmp_path / "dx.f"
    path.write_text("      SUBROUTINE DX( N, M )\n      INTEGER N\n      END\n")
    with pytest.raises(gen.GenError, match="M"):
        gen.arguments(path, "dx")


@pytest.mark.parametrize(("declaration", "want"), [
    ("INTEGER, VALUE :: X", "the argument X has the attribute VALUE"),
    ("INTEGER, INTENT( IN ), OPTIONAL :: X", "the argument X has the attribute OPTIONAL"),
    ("REAL, ALLOCATABLE :: X( : )", "the argument X has the attribute ALLOCATABLE"),
    ("REAL, POINTER :: X", "the argument X has the attribute POINTER"),
    ("INTEGER X\n      OPTIONAL X", "the argument X has the attribute OPTIONAL"),
    ("REAL X\n      DIMENSION X( * )", "the argument X has the attribute DIMENSION"),
    ("REAL X( : )", "X is an assumed-shape array"),
    ("REAL X( 3, 0: )", "X is an assumed-shape array"),
    ("REAL, DIMENSION( :, : ) :: X", "X is an assumed-shape array"),
    ("CHARACTER*( N ) Q, X", r"'\*\( N \) Q' is not understood in the declaration"),
])
def test_what_changes_how_an_argument_is_passed_is_refused(tmp_path, declaration, want):
    """Each of these was read as an ordinary argument, or a CHARACTER of length 1, until it had a check."""
    path = tmp_path / "dx.f"
    path.write_text(f"      SUBROUTINE DX( N, X )\n      INTEGER N\n      {declaration}\n      END\n")
    with pytest.raises(gen.GenError, match=rf"dx\.f: {want}"):
        gen.arguments(path, "dx")


def test_a_function_is_defined_before_it_is_called(modules):
    """gfortran 11 to 14 crash on a module that calls one of its functions above the function's definition."""
    for name, text in modules.items():
        code = re.sub(r"^ *!.*$", "", text.partition("\ncontains\n")[2], flags=re.M)
        for f in re.finditer(r"^  (?:(?:pure|elemental|recursive) )*function (\w+)", code, re.M):
            assert not re.search(rf"\b{f.group(1)}\(", code[: f.start()]), f"{name}: {f.group(1)}"
