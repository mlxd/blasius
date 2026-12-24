# SPDX-License-Identifier: Apache-2.0
"""A drop-in library exports every name of its tables in the spelling it is for (scipy_dgemm_ and
scipy_cblas_dgemm for one, dgemm_ for another), the mark BLASius knows it by, and nothing else."""

import re
import subprocess

COUNTS = {"BLAS": 155, "CBLAS": 142, "LAPACK": 1934, "LAPACKE": 2483}
MARK = "blasius_dropin_library"


def table_names(directories) -> dict[str, list[str]]:
    tables = {p.name: p.read_text() for d in directories for p in d.glob("*_functions.inc")}
    c = {t.upper(): re.findall(r"^BL_FN\([^,]*, *(\w+),", tables[f"{t}_functions.inc"], re.M)
         for t in ("cblas", "lapacke")}
    blas, lapack = tables["fortran_functions.inc"].split("/* LAPACK */")
    fortran = {t: re.findall(r"^BL_FORTRAN\(\w+, *(\w+)\)", text, re.M) for t, text in (("BLAS", blas), ("LAPACK", lapack))}
    return c | fortran


def test_exports_are_the_tables(request):
    get = request.config.getoption
    names = table_names(get("--tables"))
    assert {t: len(n) for t, n in names.items()} == COUNTS
    want = {MARK}
    for table in get("--sets").split(","):
        suffix = get("--c-suffix") if table in ("CBLAS", "LAPACKE") else get("--fortran-suffix")
        want |= {f"{get('--prefix')}{n}{suffix}" for n in names[table]}

    out = subprocess.run([get("--nm"), "-D", "--defined-only", get("--library")], check=True, capture_output=True,
                         text=True).stdout
    have = {line.split()[-1] for line in out.splitlines()}
    assert have == want, f"missing {sorted(want - have)[:5]}, extra {sorted(have - want)[:5]}"
    print(f"{len(have)} exports")
