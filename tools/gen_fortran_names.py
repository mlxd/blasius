#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Generate the Fortran name table and its entry points from Reference-LAPACK.

Reads the routine declarations of the Reference-LAPACK that ext/ref-lapack.pin
names (ref_lapack.py; read, never compiled) and writes:

  include/blasius/fortran_functions.inc
                        BL_FORTRAN(result, name): one row per routine, the
                        table everything else about these names is made from
                        (register_provider.h, src/compat, the export checks).
  src/mgr/generated/fortran_routines.hpp
                        enum class FortranRoutine and kFortranRoutines: the
                        routine's index into a provider's symbol table, its
                        result, which argument INFO is, and the provider name
                        tried first (PREFER).
  src/mgr/generated/fortran_trampolines.inc
                        one assembly row per routine for fortran_trampolines.cpp,
                        less the COMPLEX functions, which fortran_stubs.cpp
                        writes in C++.

A routine is the one declaration of the file named after it: `SUBROUTINE`, or a
typed `FUNCTION`, whose result is on the statement (fixed form) or declared in
the body (free form). A file that declares anything else, but for the few names in
HELPERS, fails the generation. So does an INFO argument that is not a subroutine's last.
The table has the BLAS and LAPACK of an ordinary build of the release: no
deprecated or test-matrix routine, and none of the extra-precise ones that need
the XBLAS library.

The rows of a set are appended in the order of read_sets(), so adding a set does
not move an existing index. Output is deterministic.

Usage: /usr/bin/python3 tools/gen_fortran_names.py [--ref-lapack DIR]
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path
from typing import NamedTuple

# No __pycache__ beside the tools: the import is only for the shared resolver.
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import ref_lapack  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
TABLE = Path("include/blasius/fortran_functions.inc")
ROUTINES = Path("src/mgr/generated/fortran_routines.hpp")
TRAMPOLINES = Path("src/mgr/generated/fortran_trampolines.inc")

# LAPACK's own directory. SRC/CMakeLists.txt compiles the lists ?XLASRC only with XBLAS.
LAPACK_SRC = Path("SRC")
XBLAS_LISTS = re.compile(r"\bset\([SDCZ]XLASRC\s([^)]*)\)")
# Two modules, which define no routine to call.
MODULES = {"la_constants.f90", "la_xisnan.F90"}
# The LAPACK routines the release keeps in INSTALL/, and the file that declares each: the timers
# come in one version per compiler, all with the same declaration.
INSTALL = {
    "dlamch": "dlamch.f", "slamch": "slamch.f", "ilaver": "ilaver.f",
    "droundup_lwork": "droundup_lwork.f", "sroundup_lwork": "sroundup_lwork.f",
    "dsecnd": "dsecnd_INT_ETIME.f", "second": "second_INT_ETIME.f",
}
# Routines a file declares behind the one it is named after, for that one's own use.
HELPERS = {f"{p}{name}" for p in "SD" for name in ("LADIV1", "LADIV2", "LAMC3")}

# The provider routine to call for a name, when the provider has it. ?gemmtr is the reference's
# name for ?gemmt, with the same arguments; OpenBLAS 0.3.34's ?gemmtr computes a wrong result and
# its ?gemmt a right one, and oneMKL has only ?gemmt.
PREFER = {f"{p}gemmtr": f"{p}gemmt" for p in "sdcz"}

# Subroutines whose INFO argument is an input, which must not be written: the error handlers.
INFO_IN = {"xerbla", "xerbla_array"}

# A Fortran result type to the table's word for it.
RESULTS = {
    "INTEGER": "INTEGER",
    "LOGICAL": "LOGICAL",
    "REAL": "REAL",
    "DOUBLE PRECISION": "DOUBLE_PRECISION",
    "COMPLEX": "COMPLEX",
    "COMPLEX*16": "DOUBLE_COMPLEX",
    "CHARACTER*1": "CHARACTER",
}
SUBROUTINE = "SUBROUTINE"
# Results that come back differently per Fortran return convention: written in C++, no trampoline.
# A REAL one does too, under f2c only, and is a Gap there. A CHARACTER one never does: every
# convention passes the address and the length of the result ahead of the arguments.
TYPED = ("COMPLEX", "DOUBLE_COMPLEX")

# The licence tag is split so `reuse lint` reads only this file's own tag.
SPDX_C = "/* SPDX-" "License-Identifier: Apache-2.0 */\n"
SPDX_CXX = "// SPDX-" "License-Identifier: Apache-2.0\n"


class GenError(Exception):
    """A source file the generator does not understand."""


class Routine(NamedTuple):
    name: str    # lower case, no underscore: "dgemm"
    result: str  # SUBROUTINE, or a word of RESULTS
    info: int = 0  # which argument the output INFO is, counted from 1; 0 when there is none


def statements(path: Path) -> list[str]:
    """The file's statements in upper case, comments dropped, continuation lines joined."""
    out: list[str] = []
    fixed = path.suffix in (".f", ".F")
    joined = False
    for line in path.read_text(encoding="latin-1").upper().splitlines():
        if fixed:
            if not line.strip() or line[0] in "*C!#":  # `#`: a preprocessor line of a .F file
                continue
            line = line.split("!")[0]
            if len(line) > 5 and line[5] not in " 0" and not line[:5].strip():
                out[-1] += " " + line[6:].strip()
                continue
            out.append(line.strip())
        else:
            text = line.split("!")[0].strip()
            if not text:
                continue
            more = text.endswith("&")
            text = text.rstrip("&").strip().removeprefix("&").strip()
            if joined:
                out[-1] += " " + text
            else:
                out.append(text)
            joined = more
    return [s for s in out if s]


def free_form_result(name: str, body: list[str], path: Path) -> str:
    """The result type of a function declared in its body: `real(wp) :: DNRM2`, wp = kind(1.d0)."""
    kinds = [m.group(1) for s in body if (m := re.search(r"\bWP\s*=\s*KIND\(\s*1\.([ED])0\s*\)", s))]
    for s in body:
        if m := re.fullmatch(rf"(REAL|COMPLEX)\(\s*WP\s*\)\s*::\s*{name}", s):
            if len(kinds) != 1:
                raise GenError(f"{path.name}: no single `wp = kind(...)`")
            single = kinds[0] == "E"
            if m.group(1) == "REAL":
                return "REAL" if single else "DOUBLE_PRECISION"
            return "COMPLEX" if single else "DOUBLE_COMPLEX"
    raise GenError(f"{path.name}: the type of function {name} was not found")


def info_position(name: str, arguments: str, path: Path) -> int:
    """Which of a subroutine's arguments is its output INFO, from 1; 0 for none."""
    names = [a.strip() for a in arguments.split(",")]
    if "INFO" not in names or name in INFO_IN:
        return 0
    if names[-1] != "INFO":
        raise GenError(f"{path.name}: INFO is not the last argument")
    return len(names)


def routine_of(path: Path, wanted: str | None = None) -> Routine:
    """The routine a source file declares, which carries the file's name unless `wanted` gives it."""
    wanted = wanted or path.stem.lower()
    body = statements(path)
    declared = [m for s in body if (m := re.match(r"(?:(.*\S)\s+)?(SUBROUTINE|FUNCTION)\s+(\w+)\s*\(([^)]*)\)", s))
                and not (m.group(1) or "").startswith("END") and m.group(3) not in HELPERS]
    if len(declared) != 1:
        raise GenError(f"{path.name}: {len(declared)} routines declared, expected one")
    kind_of, what, name, arguments = declared[0].groups()
    kind_of = (kind_of or "").removeprefix("RECURSIVE").strip() or None
    if name.lower() != wanted:
        raise GenError(f"{path.name}: declares {name}, not the routine it is named after")
    if what == SUBROUTINE:
        if kind_of:
            raise GenError(f"{path.name}: unknown prefix '{kind_of}'")
        return Routine(name.lower(), SUBROUTINE, info_position(name.lower(), arguments, path))
    if kind_of is None:
        return Routine(name.lower(), free_form_result(name, body, path))
    if kind_of not in RESULTS:
        raise GenError(f"{path.name}: unknown result type '{kind_of}'")
    return Routine(name.lower(), RESULTS[kind_of])


def sources(directory: Path) -> list[Path]:
    files = [p for p in directory.glob("*") if p.suffix in (".f", ".F", ".f90", ".F90")]
    if not files:
        raise GenError(f"no Fortran sources in {directory}")
    return files


def xblas_files(ref: Path) -> set[str]:
    """The files of SRC that only a build with XBLAS compiles."""
    path = ref / LAPACK_SRC / "CMakeLists.txt"
    lists = XBLAS_LISTS.findall(path.read_text())
    if len(lists) != 4:
        raise GenError(f"{path}: {len(lists)} ?XLASRC lists, expected one per precision")
    return set(" ".join(lists).split())


def read_sets(ref: Path) -> list[tuple[str, list[Routine]]]:
    """The BLAS and the LAPACK routines, each set in name order."""
    blas = [routine_of(p) for p in sources(ref / "BLAS" / "SRC")]
    skip = xblas_files(ref) | MODULES
    lapack = [routine_of(p) for p in sources(ref / LAPACK_SRC) if p.name not in skip]
    lapack += [routine_of(ref / "INSTALL" / file, name) for name, file in INSTALL.items()]
    # SRC repeats BLAS routines a LAPACK built without its BLAS needs (xerbla).
    known = set(blas)
    sets = [("BLAS", sorted(blas)), ("LAPACK", sorted(r for r in lapack if r not in known))]
    names = [r.name for _label, rows in sets for r in rows]
    if len(names) != len(set(names)):
        raise GenError("a routine is declared twice")
    if unknown := set(PREFER) - set(names):
        raise GenError(f"PREFER names no routine of the table: {sorted(unknown)}")
    return sets


def header(spdx: str, name: str, brief: list[str], body: list[str], version: str) -> str:
    lines = [f"@file {name}", "@brief " + brief[0], *("       " + b for b in brief[1:]), "",
             f"GENERATED by tools/gen_fortran_names.py from Reference-LAPACK {version}.",
             "Do not hand-edit; regenerate instead.", "", *body]
    return spdx + "/**\n" + "".join(f" * {line}".rstrip() + "\n" for line in lines) + " */\n"


def table_inc(sets, version: str) -> str:
    out = header(SPDX_C, TABLE.name,
                 ["The Fortran routines BLASius has entry points for, one BL_FORTRAN(result, name) row each."],
                 ["Define BL_FORTRAN before including it. `name` is the routine in lower case",
                  "with no underscore (dgemm); libblasius exports blasius_dgemm_ (32-bit",
                  "integers) and blasius_dgemm_64_ (64-bit integers) for it. `result` is",
                  "SUBROUTINE or a function's result type, as a word that names no C type.",
                  "BL_NO_FORTRAN_BLAS or BL_NO_FORTRAN_LAPACK, defined before it, leaves that set out.",
                  "", *(f"{label}: {len(rows)} routines." for label, rows in sets)], version)
    for label, rows in sets:
        out += (f"\n#ifndef BL_NO_FORTRAN_{label}\n/* {label} */\n" +
                "".join(f"BL_FORTRAN({r.result}, {r.name})\n" for r in rows) + "#endif\n")
    return out


def routines_hpp(sets, version: str) -> str:
    rows = [r for _label, rs in sets for r in rs]
    guard = "BLASIUS_MGR_GENERATED_FORTRAN_ROUTINES_HPP"
    out = header(SPDX_CXX, ROUTINES.name,
                 ["The Fortran routine index: one enumerator and one row per Fortran entry point."],
                 ["Included by routine_index.hpp, which documents the contract; include that.",
                  "The enumerator's value is the routine's index into a symbol table's",
                  "Fortran entries, and the number its trampoline passes",
                  "(generated/fortran_trampolines.inc)."], version)
    out += f"#ifndef {guard}\n#define {guard}\n\n"
    out += "#include <array>\n#include <cstddef>\n#include <cstdint>\n#include <string_view>\n\n"
    out += "namespace blasius::detail {\n\n"
    out += "/** @brief Index of a Fortran entry point; the enumerator is the routine's name (`dgemm`). */\n"
    index_type = "std::uint8_t" if len(rows) <= 256 else "std::uint16_t"
    out += f"enum class FortranRoutine : {index_type} {{\n" + "".join(f"    {r.name},\n" for r in rows) + "};\n\n"
    out += "/** @brief What a Fortran routine returns. */\n"
    out += "enum class FortranResult : std::uint8_t {\n"
    out += "".join(f"    {w},\n" for w in (SUBROUTINE, *RESULTS.values())) + "};\n\n"
    out += ("/** @brief One Fortran entry point. Each view is a string literal, so NUL-terminated. */\n"
            "struct FortranRoutineInfo {\n"
            "    std::string_view name;   /**< the routine: `dgemm` */\n"
            "    FortranResult result;    /**< what it returns */\n"
            "    std::uint8_t info;       /**< which argument the output INFO is, from 1; 0 when there is none */\n"
            "    std::string_view prefer; /**< the provider's routine to call when it has it; else empty */\n"
            "};\n\n")
    out += ("/** @brief Every Fortran entry point, by index. */\n"
            "inline constexpr auto kFortranRoutines = std::to_array<FortranRoutineInfo>({\n")
    out += "".join(f'    {{.name = "{r.name}", .result = FortranResult::{r.result}, .info = {r.info}, .prefer = "{PREFER.get(r.name, "")}"}},\n'
                   for r in rows)
    out += "});\n\n"
    out += ("/** @brief Number of Fortran entry points per width; the size of a symbol table's Fortran entries. */\n"
            "inline constexpr std::size_t kFortranRoutineCount = kFortranRoutines.size();\n\n")
    out += "} // namespace blasius::detail\n\n" + f"#endif // {guard}\n"
    return out


def trampolines_inc(sets, version: str) -> str:
    rows = [r for _label, rs in sets for r in rs]
    typed = [r.name for r in rows if r.result in TYPED]
    out = header(SPDX_CXX, TRAMPOLINES.name,
                 ["One trampoline row per Fortran entry point: its name and FortranRoutine index."],
                 ["Included by fortran_trampolines.cpp after the assembler macro",
                  "blasius_fortran_entry, which emits both widths of a row. Left out, because",
                  "a COMPLEX result depends on the provider's Fortran return convention and",
                  "fortran_stubs.cpp writes them in C++:",
                  *(f"  {n}" for n in typed)], version)
    out += "// NOLINTNEXTLINE(portability-no-assembler): see fortran_trampolines.cpp\n"
    out += 'asm(R"(\n'
    out += "".join(f"    blasius_fortran_entry {r.name}, {i}\n" for i, r in enumerate(rows) if r.result not in TYPED)
    return out + ')");\n'


def generate(ref: Path, out: Path) -> str:
    """Write the three files under `out`; returns a one-line summary."""
    sets = read_sets(ref)
    version = ref_lapack.read_pin()["version"].removeprefix("v")
    for path, text in ((TABLE, table_inc(sets, version)), (ROUTINES, routines_hpp(sets, version)),
                       (TRAMPOLINES, trampolines_inc(sets, version))):
        (out / path).parent.mkdir(parents=True, exist_ok=True)
        (out / path).write_text(text)
    return ", ".join(f"{len(rows)} {label}" for label, rows in sets) + " Fortran routines"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ref_lapack.add_argument(ap)
    ap.add_argument("--out", type=Path, default=ROOT, help="the tree to write into (default: this one)")
    args = ap.parse_args()
    try:
        print(generate(ref_lapack.resolve(args.ref_lapack), args.out))
    except (GenError, ref_lapack.RefLapackError) as e:
        print(f"gen_fortran_names: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
