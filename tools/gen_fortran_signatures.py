#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Generate the C signature of every Fortran routine, from ext/ref-lapack.arguments.

Writes DIR/src/mgr/generated/fortran_signatures.inc, one row per routine of
include/blasius/fortran_functions.inc and in its order. libblasius's Fortran stubs
(src/mgr/fortran_stubs.cpp), the plain-name archives and the drop-in libraries (src/compat) are made
from it.

ext/ref-lapack.arguments is a short, committed record of the arguments that the pinned
Reference-LAPACK declares, so a build needs none of its sources. The generation fails when the record
and fortran_functions.inc do not hold the same routines and results.

--record writes the record out of the sources: the routines are those of gen_fortran_names.py, and
their arguments are read as the Fortran modules' are (gen_fortran_modules.py). A declaration neither
knows, a CHARACTER one of another length for one, stops it. A stub passes on as many arguments as the
record has, and a hidden length of 1 for each CHARACTER(1) one, so both have to hold in the next release
too. tools/ci/test_gen_fortran_signatures.py compares the record with the pinned release and names each
routine that differs. After a look at those, --record writes it again.

Output is deterministic.

Usage: python3 tools/gen_fortran_signatures.py --out DIR
       python3 tools/gen_fortran_signatures.py --record [--ref-lapack DIR]
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

# No __pycache__ beside the tools: the import is only for the shared readers.
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import gen_fortran_modules as modules  # noqa: E402
import gen_fortran_names as names  # noqa: E402
import generated_tree  # noqa: E402
import ref_lapack  # noqa: E402

LIST = Path("src/mgr/generated/fortran_signatures.inc")
RECORD = Path("ext/ref-lapack.arguments")

PROCEDURE = "procedure"
TEXT = "character(len=*)"
# A Fortran type to the C type its address has, and to its letter in the record.
TYPES = {
    "integer(ik)": ("BLASIUS_INT*", "i"),
    "logical(lk)": ("BLASIUS_INT*", "l"),
    "real(sp)": ("float*", "s"),
    "real(dp)": ("double*", "d"),
    "complex(sp)": ("blasius_complex_float*", "c"),
    "complex(dp)": ("blasius_complex_double*", "z"),
    "character(len=1)": ("char*", "a"),
    TEXT: ("char*", "t"),
    PROCEDURE: ("blasius_select_fn", "p"),
}
KINDS = {letter: kind for kind, (_type, letter) in TYPES.items()}
RESULTS = {
    names.SUBROUTINE: "void", "INTEGER": "BLASIUS_INT", "LOGICAL": "BLASIUS_INT", "REAL": "float",
    "DOUBLE_PRECISION": "double", "COMPLEX": "blasius_complex_float", "DOUBLE_COMPLEX": "blasius_complex_double",
    "CHARACTER": "void",
}
# A function's result to its letter in the record.
RESULT_LETTERS = {result: TYPES[kind][1] for result, kind in modules.RESULTS.items()}
# The real precision that belongs to a complex one.
REAL = {"c": "s", "z": "d"}
# oneMKL has these with an INFO at the end, as LAPACK 3.7.0 had. fortran_stubs.cpp says what follows from it.
SPARE_INFO = {f"{p}{name}_aa" for name, precisions in (("lasyf", "sdcz"), ("lahef", "cz")) for p in precisions}

# The licence tag is split so `reuse lint` reads only this file's own tag.
SPDX = "SPDX-" "License-Identifier: Apache-2.0"

Signature = tuple[names.Routine, list[tuple[str, str]]]


def read(ref: Path) -> list[tuple[str, list[Signature]]]:
    """The BLAS and the LAPACK routines of a release, each with the (name, type) of its arguments."""
    def arguments(name: str) -> list[tuple[str, str]]:
        found = modules.arguments(modules.source_of(ref, name), name)
        return [(a, PROCEDURE if kind.endswith(", external") else kind) for a, kind, _array in found]
    return [(label, [(r, arguments(r.name)) for r in rows]) for label, rows in names.read_sets(ref)]


def row(routine: names.Routine, arguments: list[tuple[str, str]]) -> str:
    """One routine's line."""
    if routine.name in SPARE_INFO and arguments[-1][1] == "integer(ik)":
        raise names.GenError(f"{routine.name} has an INFO again, so SPARE_INFO should not name it")
    params = [(TYPES[kind][0], a) for a, kind in arguments]
    text = any(kind == TEXT for _a, kind in arguments)
    if text:
        params += [("size_t", f"{a}_len") for a, kind in arguments if kind.startswith("character")]
    if routine.result == "CHARACTER":
        if any(kind.startswith("character") for _a, kind in arguments):
            raise names.GenError(f"{routine.name}: a CHARACTER function with a CHARACTER argument is not known")
        params = [("char*", "result"), ("size_t", "result_len"), *params]
        text = True
    kind = "COMPLEX" if routine.result in names.TYPED else "TEXT" if text else "INFO" if routine.name in SPARE_INFO else "FN"
    return (f"BL_FORTRAN_{kind}({RESULTS[routine.result]}, {routine.name}, "
            f"({', '.join(f'{t} {a}' for t, a in params) or 'void'}), ({', '.join(a for _t, a in params)}))\n")


def signatures_inc(sets: list[tuple[str, list[Signature]]]) -> str:
    out = f"""\
/* {SPDX} */
/**
 * @file {LIST.name}
 * @brief The Fortran routines as C declares them, one BL_FORTRAN_<kind>(result, name, params, args)
 *        row each, in the order of fortran_functions.inc.
 *
 * GENERATED by tools/gen_fortran_signatures.py from {RECORD}.
 * Do not hand-edit; regenerate instead.
 *
 * Internal to the build and not installed. Define BLASIUS_INT, the integer type, and BL_FORTRAN_FN
 * before including it. It may be included again. Every argument is an address, INTEGER and LOGICAL
 * ones of BLASIUS_INT. The kinds differ in what a call into a provider needs besides the arguments;
 * a kind that is not defined is taken as BL_FORTRAN_FN:
 *
 *   BL_FORTRAN_FN       a hidden length of 1 for each `char*`, a CHARACTER(1)
 *   BL_FORTRAN_TEXT     nothing: a routine that takes or returns text has its lengths in the row
 *   BL_FORTRAN_INFO     as BL_FORTRAN_FN, but oneMKL's has one more argument (fortran_stubs.cpp)
 *   BL_FORTRAN_COMPLEX  a COMPLEX result, which depends on the provider's Fortran compiler
 *
 * BL_NO_FORTRAN_BLAS or BL_NO_FORTRAN_LAPACK, defined before it, leaves that set out.
 */
#ifndef BL_FORTRAN_TEXT
#define BL_FORTRAN_TEXT BL_FORTRAN_FN
#endif
#ifndef BL_FORTRAN_INFO
#define BL_FORTRAN_INFO BL_FORTRAN_FN
#endif
#ifndef BL_FORTRAN_COMPLEX
#define BL_FORTRAN_COMPLEX BL_FORTRAN_FN
#endif
"""
    for label, rows in sets:
        out += (f"\n#ifndef BL_NO_FORTRAN_{label}\n/* {label}: {len(rows)} routines. */\n" +
                "".join(row(r, a) for r, a in rows) + "#endif\n")
    return out


def shape(routine: names.Routine, arguments: list[tuple[str, str]]) -> tuple[str, str, str]:
    """(precision, rest of the name, shape) of a routine for the record. The shape is a letter per
    argument and, after a colon, the result's: x is the routine's own precision and r the real one
    that belongs to it, so that most families of four need one line."""
    precision = routine.name[0] if routine.name[0] in "sdcz" else ""
    own = {} if not precision else {precision: "x"} if precision in "sd" else {precision: "x", REAL[precision]: "r"}
    letters = "".join(own.get(letter, letter) for letter in (TYPES[kind][1] for _a, kind in arguments))
    returns = RESULT_LETTERS.get(routine.result, "")
    return precision, routine.name[len(precision):], f"{letters}:{own.get(returns, returns)}".rstrip(":") or "-"


def record(sets: list[tuple[str, list[Signature]]], version: str) -> str:
    """The text of RECORD."""
    families: dict[tuple[str, str], str] = {}
    for precision, name, letters in (shape(r, a) for _label, rows in sets for r, a in rows):
        families[name, letters] = families.get((name, letters), "") + (precision or "-")
    return f"""\
# {SPDX}
# The arguments of the Fortran routines in Reference-LAPACK {version}. The build makes the
# signatures of the Fortran entry points from this file, so it needs no Reference-LAPACK sources.
# Written by tools/gen_fortran_signatures.py --record;
# tools/ci/test_gen_fortran_signatures.py checks it against the pinned release.
#
#   <name without its precision> <precisions, or -> <a letter per argument>[:<result>]
#
# i INTEGER, l LOGICAL, a CHARACTER(1), t CHARACTER(*), p a procedure, s d c z the four precisions,
# x the routine's own precision, r the real one that belongs to it; - alone for no argument.
""" + "".join(f"{name} {precisions} {letters}\n" for (name, letters), precisions in sorted(families.items()))


def read_record(text: str) -> dict[str, str]:
    """A record's routines: name to shape."""
    out = {}
    for line in text.splitlines():
        if not line.startswith("#"):
            name, precisions, letters = line.split()
            out.update({p.replace("-", "") + name: letters for p in precisions})
    return out


def declared(name: str, shape_: str) -> tuple[str, list[tuple[str, str]]]:
    """The result and the arguments behind a routine's shape. The record has no argument names, so they
    are a1, a2 and so on."""
    own = {} if name[0] not in "sdcz" else {"x": name[0], "r": REAL.get(name[0], "")}
    letters, _, returns = shape_.partition(":")
    results = {letter: result for result, letter in RESULT_LETTERS.items()} | {"": names.SUBROUTINE}
    try:
        return (results[own.get(returns, returns)],
                [(f"a{i}", KINDS[own.get(c, c)]) for i, c in enumerate(letters.replace("-", ""), 1)])
    except KeyError as e:
        raise names.GenError(f"{RECORD}: {name} has an unknown letter in {shape_}") from e


def from_record(recorded: str, table: str) -> list[tuple[str, list[Signature]]]:
    """What read() gives, but from the texts of RECORD and fortran_functions.inc."""
    routines = {name: declared(name, letters) for name, letters in read_record(recorded).items()}
    sets: list[tuple[str, list[Signature]]] = []
    wrong = []
    for label, result, name in re.findall(r"^(?:#ifndef BL_NO_FORTRAN_(\w+)|BL_FORTRAN\((\w+), (\w+)\))$", table, re.M):
        if label:
            sets.append((label, []))
        elif name not in routines:
            wrong.append(f"{name} is not in {RECORD}")
        else:
            returns, arguments = routines.pop(name)
            if returns != result:
                wrong.append(f"{name} is {result} in {names.TABLE} and {returns} in {RECORD}")
            sets[-1][1].append((names.Routine(name, result), arguments))
    wrong += [f"{name} is not in {names.TABLE}" for name in sorted(routines)]
    if wrong:
        raise names.GenError("two files of one release differ:\n  " + "\n  ".join(wrong) +
                             "\nRun tools/gen_fortran_names.py and tools/gen_fortran_signatures.py --record.")
    return sets


def changes(before: str, after: str) -> list[str]:
    """What differs between two records, a line per routine."""
    old, new = read_record(before), read_record(after)
    return [f"{n}: " + ("not in the record" if n not in old else "no longer there" if n not in new else
                        f"{old[n]} in the record, {new[n]} in this release")
            for n in sorted(old.keys() | new.keys()) if old.get(n) != new.get(n)]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ref_lapack.add_argument(ap)
    what = ap.add_mutually_exclusive_group(required=True)
    what.add_argument("--out", type=Path, metavar="DIR", help="the generated tree to write the list into")
    what.add_argument("--record", action="store_true", help=f"write {RECORD}, and print what changes in it")
    args = ap.parse_args()
    if args.out and args.ref_lapack:
        ap.error(f"--out reads {RECORD}; --ref-lapack is for --record")
    try:
        path = names.ROOT / RECORD
        if args.record:
            text = record(read(ref_lapack.resolve(args.ref_lapack)), ref_lapack.read_pin()["version"].removeprefix("v"))
            print("\n".join(changes(path.read_text() if path.exists() else "", text)) or "no routine changed")
            path.write_text(text)
        else:
            sets = from_record(path.read_text(), (names.ROOT / names.TABLE).read_text())
            generated_tree.write(args.out / LIST, signatures_inc(sets))
            print(f"{sum(len(rows) for _label, rows in sets)} Fortran signatures")
    except (names.GenError, ref_lapack.RefLapackError) as e:
        print(f"gen_fortran_signatures: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
