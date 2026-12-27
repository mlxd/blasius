#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Generate the sources the build needs and the repository does not hold.

CMake runs this at configure time (cmake/BlasiusGeneratedSources.cmake) and
writes <build>/generated/, a tree laid out like the source tree: the routine
tables, the headers and C++ sources made from them, the signatures of the
Fortran entry points, the Fortran modules, and, with Reference-LAPACK, the code
of the Fortran Adapters. An installed BLASius has what a program needs of these,
so a program that uses one needs no Python.

Needs Python 3.9 or newer and nothing outside the standard library. The output
is deterministic, and a file whose bytes stay the same is not touched, so
running this again rebuilds nothing.

Without --ref-lapack it writes only what needs no Reference-LAPACK: no Adapter
code, and no blasius_lp64 and blasius_ilp64 Fortran modules.

  generate_sources.py --out DIR [--ref-lapack DIR]
"""

from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent

# What each generator writes.
GENERATORS = {
    "gen_cblas_inc.py": ("include/blasius/cblas_functions.inc",),
    "gen_lapacke_inc.py": ("include/blasius/lapacke_functions.inc",),
    # From the two tables above: C++'s view of them, the macro names, the redirect header and
    # the objcopy map, the C++ wrapper's 64-bit pointer overloads, and the Unserved stubs.
    "gen_dense_cpp.py": ("src/mgr/generated/dense_routines.hpp", "src/mgr/generated/dense_signatures.hpp",
                         "src/mgr/generated/lapacke_dispatched.inc"),
    "gen_name_macros.py": ("include/blasius/blasius_name_macros.h",),
    "gen_redirect.py": ("include/blasius/redirect.h", "cmake/blasius-redirect.syms"),
    "gen_int64_overloads.py": ("include/blasius/blasius_int64_overloads.inc",),
    "gen_unserved_stubs.py": ("src/mgr/generated/unserved_stubs.inc",),
    # From the C headers, the tables and, for the two width modules, Reference-LAPACK.
    "gen_fortran_modules.py": tuple(f"src/fortran/generated/{m}.f90" for m in (
        "blasius_config", "blasius", "blasius_lp64", "blasius_ilp64")),
    # From ext/ref-lapack.arguments, the committed record of Reference-LAPACK's arguments.
    "gen_fortran_signatures.py": ("src/mgr/generated/fortran_signatures.inc",),
    # From Reference-LAPACK. The CBLAS Adapter's generator reads the LAPACKE Adapter's
    # fortran_routines.inc, and checks its wrappers against cblas_functions.inc.
    "gen_lapacke_adapter.py": tuple(f"src/lapacke_adapter/generated/{f}" for f in (
        "fortran_routines.inc", "fortran_names.hpp", "fortran_thunks.inc", "renames.h", "routines.inc")),
    "gen_cblas_adapter.py": ("src/cblas_adapter/generated/fortran_blas.hpp",
                             "src/cblas_adapter/generated/cblas_wrappers.inc"),
}
# A generator reads what an earlier stage wrote; those of one stage run at the same time.
STAGES = (
    ("gen_cblas_inc.py", "gen_lapacke_inc.py"),
    ("gen_fortran_modules.py", "gen_fortran_signatures.py", "gen_lapacke_adapter.py", "gen_dense_cpp.py", "gen_name_macros.py", "gen_redirect.py",
     "gen_int64_overloads.py", "gen_unserved_stubs.py"),
    ("gen_cblas_adapter.py",),
)
JOBS = 4
# Outputs that exist only with Reference-LAPACK.
NEEDS_REF_LAPACK = {
    *(o for g in ("gen_lapacke_adapter.py", "gen_cblas_adapter.py") for o in GENERATORS[g]),
    "src/fortran/generated/blasius_lp64.f90", "src/fortran/generated/blasius_ilp64.f90",
}


def outputs(with_ref_lapack: bool) -> list[str]:
    """Every file generate() writes, relative to its tree."""
    return [o for outs in GENERATORS.values() for o in outs if with_ref_lapack or o not in NEEDS_REF_LAPACK]


def generate(out: Path, ref_lapack: Path | None) -> None:
    """Run the generators into `out`. A failed one raises CalledProcessError, its message on stderr."""
    def run(script: str) -> None:
        extra = []
        if NEEDS_REF_LAPACK.intersection(GENERATORS[script]):
            if ref_lapack:
                extra = ["--ref-lapack", str(ref_lapack)]
            elif script == "gen_fortran_modules.py":
                extra = ["--without-names"]
            else:
                return
        subprocess.run([sys.executable, "-B", str(HERE / script), "--out", str(out), *extra],
                       check=True, stdout=subprocess.DEVNULL)

    with ThreadPoolExecutor(JOBS) as pool:
        for stage in STAGES:
            list(pool.map(run, stage))


def sync(fresh: Path, out: Path, names: list[str]) -> int:
    """Make `out` hold exactly `names` as they are in `fresh`; returns how many files changed."""
    changed = 0
    for name in names:
        data, dst = (fresh / name).read_bytes(), out / name
        if not dst.is_file() or dst.read_bytes() != data:
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(data)
            changed += 1
    for old in [p for p in out.rglob("*") if p.is_file() and p.relative_to(out).as_posix() not in names]:
        old.unlink()
        changed += 1
    return changed


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", type=Path, required=True, metavar="DIR", help="the tree to write; other files in it are removed")
    ap.add_argument("--ref-lapack", type=Path, metavar="DIR", help="Reference-LAPACK source tree")
    args = ap.parse_args()
    names = outputs(args.ref_lapack is not None)
    with tempfile.TemporaryDirectory(prefix="blasius-generate-") as tmp:
        try:
            generate(Path(tmp), args.ref_lapack)
        except subprocess.CalledProcessError as e:
            print(f"generate_sources: {Path(e.cmd[2]).name} failed", file=sys.stderr)
            return 1
        changed = sync(Path(tmp), args.out, names)
    print(f"{len(names)} generated files, {changed} changed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
