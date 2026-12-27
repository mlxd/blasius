#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""tools/gen_fortran_signatures.py: the C signatures it makes from ext/ref-lapack.arguments, and that
record against Reference-LAPACK.

A stub passes on the arguments a signature has and a hidden length of 1 for each CHARACTER(1) one, so
a wrong signature is a wrong call. What the generator reads out of the pinned release is compared with
the record, so a new release that changes an argument fails here, by the routine's name. It is also
compared with two other parts of the release, the documentation comments and lapack.h.

Everything is written under pytest's tmp_path; the source tree is not touched.

  .venv/bin/python -B -m pytest tools/ci/test_gen_fortran_signatures.py [--ref-lapack DIR]
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import gen_fortran_modules as modules  # noqa: E402
import gen_fortran_names as names  # noqa: E402
import gen_fortran_signatures as gen  # noqa: E402
import gen_lapacke_adapter as adapter  # noqa: E402

TEXT = {"xerbla", "ilaenv", "ilaenv2stage", "iparam2stage", "iparmq", "lsamen"}


@pytest.fixture(scope="module")
def sets(ref_lapack_dir):
    return gen.read(ref_lapack_dir)


@pytest.fixture(scope="module")
def arguments(sets) -> dict[str, list[tuple[str, str]]]:
    return {r.name: a for _label, rows in sets for r, a in rows}


@pytest.fixture(scope="module")
def recorded() -> str:
    return (ROOT / gen.RECORD).read_text()


@pytest.fixture(scope="module")
def table() -> str:
    return (ROOT / names.TABLE).read_text()


@pytest.fixture(scope="module")
def rows(recorded, table) -> dict[str, tuple[str, str, str, str]]:
    """Per routine, what the preprocessor sees: kind, result, parameters, arguments."""
    found = re.findall(r"^BL_FORTRAN_(\w+)\((\w+), (\w+), \((.*?)\), \((.*?)\)\)$", gen.signatures_inc(gen.from_record(recorded, table)), re.M)
    return {name: (kind, result, params, args) for kind, result, name, params, args in found}


def test_a_row_for_every_routine_of_the_table(rows, table):
    routines = re.findall(r"^BL_FORTRAN\((\w+), (\w+)\)$", table, re.M)
    assert list(rows) == [name for _result, name in routines]
    results = {"SUBROUTINE": "void", "INTEGER": "BLASIUS_INT", "LOGICAL": "BLASIUS_INT", "REAL": "float", "DOUBLE_PRECISION": "double",
               "COMPLEX": "blasius_complex_float", "DOUBLE_COMPLEX": "blasius_complex_double", "CHARACTER": "void"}
    assert {name: row[1] for name, row in rows.items()} == {name: results[result] for result, name in routines}
    # A row passes each of its parameters on, in order.
    for name, (_kind, _result, params, args) in rows.items():
        assert re.findall(r"\w+(?=,|$)", params if params != "void" else "") == re.findall(r"\w+", args), name


@pytest.mark.parametrize(("name", "want"), [
    ("ddot", ("FN", "double", "BLASIUS_INT* a1, double* a2, BLASIUS_INT* a3, double* a4, BLASIUS_INT* a5", "a1, a2, a3, a4, a5")),
    ("lsame", ("FN", "BLASIUS_INT", "char* a1, char* a2", "a1, a2")),
    ("second", ("FN", "float", "void", "")),
    ("lsamen", ("TEXT", "BLASIUS_INT", "BLASIUS_INT* a1, char* a2, char* a3, size_t a2_len, size_t a3_len",
                "a1, a2, a3, a2_len, a3_len")),
    ("chla_transtype", ("TEXT", "void", "char* result, size_t result_len, BLASIUS_INT* a1", "result, result_len, a1")),
    ("zladiv", ("COMPLEX", "blasius_complex_double", "blasius_complex_double* a1, blasius_complex_double* a2", "a1, a2")),
    ("scnrm2", ("FN", "float", "BLASIUS_INT* a1, blasius_complex_float* a2, BLASIUS_INT* a3", "a1, a2, a3")),
])
def test_rows(rows, name, want):
    assert rows[name] == want


def test_a_procedure_argument(rows):
    assert rows["dgees"][2].startswith("char* a1, char* a2, blasius_select_fn a3, BLASIUS_INT* a4, double* a5,")


def test_the_routines_with_a_rule_of_their_own(rows):
    kinds = {kind: {n for n, row in rows.items() if row[0] == kind} for kind in ("TEXT", "INFO", "COMPLEX")}
    assert kinds == {
        "TEXT": TEXT | {"chla_transtype"},
        "INFO": {"slasyf_aa", "dlasyf_aa", "clasyf_aa", "zlasyf_aa", "clahef_aa", "zlahef_aa"},
        "COMPLEX": {"cdotc", "cdotu", "zdotc", "zdotu", "cladiv", "zladiv"},
    }
    # The stub adds one length to these, and they have one CHARACTER argument.
    assert {rows[n][2].count("char*") for n in kinds["INFO"]} == {1}


def documented(path: Path) -> str:
    """The documentation comment of a source file, without the comment marks."""
    lines = path.read_text(encoding="latin-1").splitlines()
    return "\n".join(re.sub(r"^\s*[*!]>?\s?", "", line) for line in lines if re.match(r"\s*[*!]", line))


# Where the documentation comment of LAPACK 3.12.1 is wrong, and the declaration was looked at.
WRONG_IN_THE_DOCUMENTATION = {("cgetsqrhrt", "a"), ("zgesvdq", "cwork")} | {
    ("slaqp2rk", a) for a in ("abstol", "reltol", "maxc2nrm", "maxc2nrmk", "relmaxc2nrmk")}


def test_the_arguments_agree_with_the_documentation(ref_lapack_dir, arguments):
    r"""`\param[in] UPLO` ... `UPLO is CHARACTER*1`, read with nothing the generator uses."""
    documentation = {
        "integer(ik)": r"INTEGER", "logical(lk)": r"LOGICAL", "real(sp)": r"REAL", "real(dp)": r"DOUBLE PRECISION|REAL\(WP\)",
        "complex(sp)": r"COMPLEX(?!\*16)", "complex(dp)": r"COMPLEX\*16|DOUBLE COMPLEX|COMPLEX\(WP\)", gen.PROCEDURE: r".*FUNCTION",
        "character(len=1)": r"CHARACTER(\*1|\(1\))?(?![*(]| STRING)", gen.TEXT: r"CHARACTER(\*\(\*\)| STRING)",
    }
    # The first type named after "<argument> is", in the argument's own entry.
    entry = r"\\param\s*\[[^\]]*\]\s*{a}\b(?:(?!\\param).)*?\b{a}\b\s+is\s+(?:an?\s+)?((?:INTEGER|LOGICAL|REAL|DOUBLE|COMPLEX|CHARACTER)[^\n]*)"
    compared, different = 0, set()
    for name, args in arguments.items():
        if "gedmd" in name:  # written in another form; lapack.h has them
            continue
        text = documented(modules.source_of(ref_lapack_dir, name))
        for a, kind in args:
            said = re.search(entry.format(a=a), text, re.IGNORECASE | re.DOTALL)
            if said:
                compared += 1
                if not re.match(documentation[kind], re.sub(r"\s*([*()])\s*|KIND=", r"\1", said[1].upper())):
                    different.add((name, a))
    assert different == WRONG_IN_THE_DOCUMENTATION
    assert compared > 23000


def test_no_argument_is_missing(ref_lapack_dir, arguments):
    """The documentation comment repeats the statement that declares the routine. Four have none."""
    without = set()
    for name, args in arguments.items():
        statement = re.search(rf"\b(?:SUBROUTINE|FUNCTION)\s+{name}\s*\(([^)]*)\)", documented(modules.source_of(ref_lapack_dir, name)),
                              re.IGNORECASE)
        if statement:
            assert [a for a, _kind in args] == re.findall(r"[a-z]\w*", statement[1].lower()), name
        else:
            without.add(name)
    assert without == {"srotg", "drotg", "crotg", "zrotg"}


def test_the_arguments_and_lengths_agree_with_lapack_h(ref_lapack_dir, arguments):
    """netlib's C prototypes, which name a hidden length for each CHARACTER argument."""
    c_type = {"lapack_int": "integer(ik)", "lapack_logical": "logical(lk)", "float": "real(sp)", "double": "real(dp)",
              "lapack_complex_float": "complex(sp)", "lapack_complex_double": "complex(dp)", "char": "character(len=1)"}
    compared = set()
    for _macro, name, _result, params in adapter.parse_lapack_h(ref_lapack_dir / "LAPACKE"):
        # lapack.h also has routines the table leaves out: deprecated ones, and those needing XBLAS.
        if name not in arguments:
            continue
        lengths = [p for p in params if p == "FORTRAN_STRLEN"]
        theirs = [gen.PROCEDURE if "SELECT" in p else c_type[p.replace("const", "").replace("*", "").strip()]
                  for p in params[:len(params) - len(lengths)]]
        ours = [kind for _a, kind in arguments[name]]
        assert ours == theirs, name
        assert len(lengths) == ours.count("character(len=1)"), name
        compared.add(name)
    assert len(compared) > 1100
    assert {n for n in arguments if "gedmd" in n} <= compared


def test_the_release_is_the_recorded_one(sets, recorded):
    """After a bump of ext/ref-lapack.pin: each routine named here has other arguments than BLASius's
    stubs were last checked with. Look at each, then run tools/gen_fortran_signatures.py --record."""
    version = names.ref_lapack.read_pin()["version"].removeprefix("v")
    now = gen.record(sets, version)
    assert gen.changes(recorded, now) == []
    assert recorded == now, "no routine changed; write the record of this release with tools/gen_fortran_signatures.py --record"


def test_the_record_gives_back_what_was_read(sets, recorded, table):
    """Every routine's result and argument types, in order. The names of the arguments are not recorded."""
    def types(of):
        return [(label, [(r.name, r.result, [kind for _a, kind in a]) for r, a in rows]) for label, rows in of]
    assert types(gen.from_record(recorded, table)) == types(sets)


def test_the_record_has_every_routine(arguments, recorded):
    shapes = gen.read_record(recorded)
    assert shapes.keys() == arguments.keys()
    assert shapes["dgemm"] == shapes["zgemm"] == "aaiiixxixixxi"
    assert shapes["ilaenv"] == "ittiiii:i"
    assert shapes["dlamch"] == "a:x"
    assert shapes["scnrm2"] == "ici:x"


@pytest.mark.parametrize(("old", "new", "want"), [
    ("BL_FORTRAN(SUBROUTINE, dgemm)\n", "", "dgemm is not in include/blasius/fortran_functions.inc"),
    ("BL_FORTRAN(SUBROUTINE, dgemm)\n", "BL_FORTRAN(SUBROUTINE, dgemm)\nBL_FORTRAN(SUBROUTINE, dgemm9)\n",
     "dgemm9 is not in ext/ref-lapack.arguments"),
    ("BL_FORTRAN(DOUBLE_PRECISION, ddot)", "BL_FORTRAN(REAL, ddot)",
     "ddot is REAL in include/blasius/fortran_functions.inc and DOUBLE_PRECISION in ext/ref-lapack.arguments"),
    ("BL_FORTRAN(DOUBLE_PRECISION, ddot)", "BL_FORTRAN(SUBROUTINE, ddot)",
     "ddot is SUBROUTINE in include/blasius/fortran_functions.inc and DOUBLE_PRECISION in ext/ref-lapack.arguments"),
], ids=["not-in-table", "not-in-record", "result", "no-result"])
def test_a_table_of_another_release_stops_the_generator(recorded, table, old, new, want):
    assert table.count(old) == 1
    with pytest.raises(names.GenError, match=rf"\n  {re.escape(want)}\n"):
        gen.from_record(recorded, table.replace(old, new))


def test_an_unknown_letter_stops_the_generator(recorded, table):
    with pytest.raises(names.GenError, match="lsame has an unknown letter in aq:l"):
        gen.from_record(recorded.replace("lsame - aa:l", "lsame - aq:l"), table)


def test_the_build_needs_no_sources(tmp_path):
    """The step takes no --ref-lapack, so nobody can make it depend on one."""
    script = [sys.executable, "-B", str(ROOT / "tools/gen_fortran_signatures.py"), "--out", str(tmp_path)]
    assert subprocess.run(script, capture_output=True, text=True).stdout == "2089 Fortran signatures\n"
    refused = subprocess.run([*script, "--ref-lapack", str(tmp_path)], capture_output=True, text=True)
    assert refused.returncode == 2 and "--ref-lapack is for --record" in refused.stderr


@pytest.fixture
def edited(tmp_path, ref_lapack_dir):
    """A function that gives a release with one source file changed. All others are links."""
    def make(file: str, old: str, new: str) -> Path:
        changed = ref_lapack_dir / file
        for directory in ("BLAS/SRC", "SRC", "INSTALL"):
            (tmp_path / directory).mkdir(parents=True)
            for path in (ref_lapack_dir / directory).iterdir():
                if path.is_file() and path != changed:
                    (tmp_path / directory / path.name).symlink_to(path.resolve())
        text = changed.read_text(encoding="latin-1")
        code = re.sub(r"^\*.*\n", "", text, flags=re.M)  # the comments repeat the declaration
        assert code.count(old) == 1, f"{old!r} is {code.count(old)} times in {file}"
        (tmp_path / file).write_text(code.replace(old, new), encoding="latin-1")
        return tmp_path
    return make


@pytest.mark.parametrize(("file", "old", "new", "want"), [
    # One argument fewer.
    ("BLAS/SRC/dtrsv.f", "(UPLO,TRANS,DIAG,N,A,LDA,X,INCX)", "(UPLO,TRANS,DIAG,N,A,LDA,X)",
     "dtrsv: aaaixixi in the record, aaaixix in this release"),
    # Text where there was one character: a length of 1 would be wrong.
    ("BLAS/SRC/dtrsv.f", "CHARACTER DIAG,TRANS,UPLO", "CHARACTER*(*) DIAG,TRANS,UPLO",
     "dtrsv: aaaixixi in the record, tttixixi in this release"),
    # The same number of arguments, and another type: LOGICAL is an INTEGER to C.
    ("SRC/dlasyf_aa.f", "INTEGER            M, NB, J1, LDA, LDH", "INTEGER            M, NB, LDA, LDH\n      LOGICAL            J1",
     "dlasyf_aa: aiiixiixix in the record, aliixiixix in this release"),
    # Another result.
    ("BLAS/SRC/dasum.f", "DOUBLE PRECISION FUNCTION DASUM", "REAL FUNCTION DASUM",
     "dasum: ixi:x in the record, ixi:s in this release"),
], ids=["count", "text", "type", "result"])
def test_a_changed_declaration_is_named(edited, recorded, file, old, new, want):
    now = gen.record(gen.read(edited(file, old, new)), "0")
    assert gen.changes(recorded, now) == [want]


def test_an_unknown_character_length_stops_the_generator(edited):
    with pytest.raises(names.GenError, match=r"dtrsv\.f: CHARACTER\*2 is not a known length"):
        gen.read(edited("BLAS/SRC/dtrsv.f", "CHARACTER DIAG,TRANS,UPLO", "CHARACTER*2 DIAG,TRANS,UPLO"))


def test_an_info_that_came_back_stops_the_generator():
    """The spare INFO of these six is for a provider alone."""
    with pytest.raises(names.GenError, match="slasyf_aa has an INFO again"):
        gen.row(names.Routine("slasyf_aa", names.SUBROUTINE), [("uplo", "character(len=1)"), ("info", "integer(ik)")])


def test_a_new_and_a_lost_routine_are_named():
    assert gen.changes("asum ds ixi:x\n", "asum d ixi:x\nxerbla - ti\n") == ["sasum: no longer there", "xerbla: not in the record"]
