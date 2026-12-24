#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""blasius.h switch matrix, for one compiler and one language.

Each row compiles tests/header/header_tu.c with a set of header switches
(names: default / BLASIUS_PREFIXED / BLASIUS_COMPAT; width: default /
BLASIUS_ILP64; BLASIUS_INT64; the forced macro-name path), then checks

  1. it compiles with -Werror (so a wrong declaration or index type fails),
  2. the object's undefined symbols are exactly the expected name family
     (`nm -u`; a leading Mach-O underscore is ignored),
  3. it links against fake_blasius.c and runs, returning 0 only when every
     call bound to the symbol the row expects.

Rows that must fail to compile (a wrong-size or wrong-signedness
BLASIUS_INT64) check the static assert's message.

Each row is one pytest test, named after the row:

  python -I -B -m pytest check_header_matrix.py --cc gcc --lang c --src <repo> --work <dir> [--ref-lapack <dir>]

pytest exits 77 when the compiler is not installed (CTest SKIP_RETURN_CODE;
conftest.py). Mach-O naming (the `_` of
__USER_LABEL_PREFIX__) is only exercised when this runs on macOS.
"""

import shutil
import subprocess
from dataclasses import dataclass, field
from pathlib import Path

import pytest


@dataclass
class Row:
    name: str
    flags: list[str]
    call: str = "cblas_ddot"
    lcall: str = "LAPACKE_dgesv"
    idx: str = "blasius_int"
    expect: int = 1  # sentinel of the symbol the calls must bind to
    # Undefined-symbol families the object must (and must not) reference.
    want: list[str] = field(default_factory=list)
    forbid: list[str] = field(default_factory=list)
    stock: str | None = None  # "first" | "last"
    extra: list[str] = field(default_factory=list)  # extra compile flags
    idamax: str | None = None
    ptr_check: str | None = None
    fails_with: str | None = None  # expected compile failure, message fragment
    std: dict[str, str] = field(default_factory=dict)


PREFIXED = ["blasius_cblas_ddot", "blasius_LAPACKE_dgesv"]
PREFIXED64 = ["blasius_cblas_ddot_64", "blasius_LAPACKE_dgesv_64"]
PLAIN = ["cblas_ddot", "LAPACKE_dgesv"]
PLAIN64 = ["cblas_ddot_64", "LAPACKE_dgesv_64"]


def rows() -> list[Row]:
    r: list[Row] = []

    # --- names: default (asm labels) --------------------------------------
    for tag, force in (("", []), ("macro-", ["-DBLASIUS_FORCE_NAME_MACROS"])):
        r += [
            Row(f"{tag}default LP64", force, idamax="cblas_idamax",
                want=["blasius_cblas_ddot", "blasius_LAPACKE_dgesv", "blasius_cblas_idamax"],
                forbid=PLAIN + PLAIN64 + PREFIXED64),
            Row(f"{tag}default, _64 spelling", force, call="cblas_ddot_64", lcall="LAPACKE_dgesv_64",
                idx="blasius_int64", expect=2, idamax="cblas_idamax_64",
                want=PREFIXED64, forbid=PLAIN + PLAIN64 + PREFIXED),
            Row(f"{tag}BLASIUS_ILP64", force + ["-DBLASIUS_ILP64"], idx="blasius_int64", expect=2,
                idamax="cblas_idamax", want=PREFIXED64, forbid=PLAIN + PLAIN64 + PREFIXED),
            Row(f"{tag}BLASIUS_ILP64, _64 spelling", force + ["-DBLASIUS_ILP64"], call="cblas_ddot_64",
                lcall="LAPACKE_dgesv_64", idx="blasius_int64", expect=2,
                want=PREFIXED64, forbid=PLAIN + PLAIN64 + PREFIXED),
            Row(f"{tag}BLASIUS_INT64=long long", force + ["-DBLASIUS_INT64=long long", "-DBLASIUS_ILP64"],
                idx="blasius_int64", expect=2, ptr_check="long long", want=PREFIXED64,
                forbid=PLAIN + PLAIN64 + PREFIXED),
            Row(f"{tag}BLASIUS_INT64=long long, _64 spelling", force + ["-DBLASIUS_INT64=long long"],
                call="cblas_ddot_64", lcall="LAPACKE_dgesv_64", idx="blasius_int64", expect=2,
                ptr_check="long long", want=PREFIXED64, forbid=PLAIN + PLAIN64 + PREFIXED),
        ]
    # --- names: BLASIUS_PREFIXED, alone and beside stock headers ----------
    for stock in (None, "first", "last"):
        label = "" if stock is None else f" with stock headers {stock}"
        r += [
            Row("BLASIUS_PREFIXED" + label, ["-DBLASIUS_PREFIXED"], call="blasius_cblas_ddot",
                lcall="blasius_LAPACKE_dgesv", idamax="blasius_cblas_idamax", stock=stock,
                want=PREFIXED, forbid=PLAIN + PLAIN64 + PREFIXED64),
            Row("BLASIUS_PREFIXED, 64" + label, ["-DBLASIUS_PREFIXED"], call="blasius_cblas_ddot_64",
                lcall="blasius_LAPACKE_dgesv_64", idx="blasius_int64", expect=2, stock=stock,
                want=PREFIXED64, forbid=PLAIN + PLAIN64 + PREFIXED),
            # The prefixed switch is independent of the width switch, which only
            # affects unsuffixed names, and there are none.
            Row("BLASIUS_PREFIXED + BLASIUS_ILP64" + label, ["-DBLASIUS_PREFIXED", "-DBLASIUS_ILP64"],
                call="blasius_cblas_ddot_64", lcall="blasius_LAPACKE_dgesv_64", idx="blasius_int64",
                expect=2, stock=stock, want=PREFIXED64, forbid=PLAIN + PLAIN64 + PREFIXED),
        ]
    # --- names: BLASIUS_COMPAT --------------------------------------------
    r += [
        Row("BLASIUS_COMPAT LP64", ["-DBLASIUS_COMPAT"], expect=3, idamax="cblas_idamax",
            want=PLAIN, forbid=PREFIXED + PREFIXED64),
        Row("BLASIUS_COMPAT, _64 spelling", ["-DBLASIUS_COMPAT"], call="cblas_ddot_64",
            lcall="LAPACKE_dgesv_64", idx="blasius_int64", expect=4, want=PLAIN64,
            forbid=PREFIXED + PREFIXED64),
        Row("BLASIUS_COMPAT + BLASIUS_ILP64", ["-DBLASIUS_COMPAT", "-DBLASIUS_ILP64"], idx="blasius_int64",
            expect=3, want=PLAIN, forbid=PREFIXED + PREFIXED64 + PLAIN64),
        Row("BLASIUS_COMPAT beats forced macros", ["-DBLASIUS_COMPAT", "-DBLASIUS_FORCE_NAME_MACROS"],
            expect=3, want=PLAIN, forbid=PREFIXED + PREFIXED64),
    ]
    # --- pedantic, and the static assert ----------------------------------
    r += [
        Row("default, -pedantic", ["-pedantic"], idamax="cblas_idamax",
            want=PREFIXED, forbid=PLAIN + PLAIN64 + PREFIXED64),
        Row("BLASIUS_INT64=long long (ILP64 spelling)", ["-DBLASIUS_INT64=long long"], call="cblas_ddot_64",
            lcall="LAPACKE_dgesv_64", idx="blasius_int64", expect=2, want=PREFIXED64,
            forbid=PLAIN + PLAIN64 + PREFIXED, ptr_check="long long"),
        Row("BLASIUS_INT64=int is rejected", ["-DBLASIUS_INT64=int"], fails_with="BLASIUS_INT64"),
        Row("BLASIUS_INT64=short is rejected", ["-DBLASIUS_INT64=short"], fails_with="BLASIUS_INT64"),
        Row("BLASIUS_INT64=unsigned long long is rejected", ["-DBLASIUS_INT64=unsigned long long"],
            fails_with="BLASIUS_INT64"),
        Row("BLASIUS_PREFIXED + BLASIUS_COMPAT is rejected", ["-DBLASIUS_PREFIXED", "-DBLASIUS_COMPAT"],
            fails_with="mutually exclusive"),
    ]
    return r


def run(cmd: list[str], **kw) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def undefined_symbols(nm: str, obj: Path) -> set[str]:
    out = run([nm, "-u", str(obj)]).stdout
    syms = set()
    for line in out.splitlines():
        parts = line.split()
        if parts:
            name = parts[-1]
            syms.add(name[1:] if name.startswith("_") and name[1:2].isalpha() else name)
    return syms


@pytest.fixture(scope="session")
def compiler(cc) -> str:
    """--cc, or skip when it is not installed."""
    if shutil.which(cc) is None:
        pytest.skip(f"{cc} not installed")
    return cc


@pytest.fixture(scope="session")
def fake_object(compiler, src, work) -> Path:
    """fake_blasius.c, the definitions each row links against, compiled once."""
    fake = work / "fake_blasius.o"
    p = run([compiler, "-x", "c", "-std=c11", "-O1", "-c", str(src / "tests" / "header" / "fake_blasius.c"),
             "-o", str(fake)])
    assert p.returncode == 0, p.stderr
    return fake


@pytest.mark.parametrize("row", rows(), ids=lambda row: row.name)
def test_row(row, compiler, lang, src, includes, ref_lapack_dir, nm, fake_object, scratch):
    here = src / "tests" / "header"
    stock = [f"-I{src / 'include' / 'ref_headers'}",
             f"-I{ref_lapack_dir / 'LAPACKE' / 'include'}",
             f"-I{here / 'stock'}"]
    std = "-std=c11" if lang == "c" else "-std=c++20"
    obj = scratch / "row.o"
    exe = scratch / "row"
    defs = [f"-DCALL={row.call}", f"-DLCALL={row.lcall}", f"-DIDX={row.idx}",
            f"-DEXPECT_DDOT={row.expect}", f"-DEXPECT_LAPACKE={row.expect}"]
    if row.idamax:
        defs.append(f"-DIDAMAX_CALL={row.idamax}")
    if row.ptr_check:
        defs.append(f"-DPTR_CHECK={row.ptr_check}")
    if row.stock:
        defs += [f"-DSTOCK_{row.stock.upper()}"] + stock
    cmd = [compiler, "-x", lang, std, "-O1", "-Wall", "-Wextra", "-Werror", *includes, *row.flags,
           *defs, *row.extra, "-c", str(here / "header_tu.c"), "-o", str(obj)]
    p = run(cmd)
    if row.fails_with is not None:
        assert p.returncode != 0 and row.fails_with in (p.stderr + p.stdout), (
            f"expected a compile error mentioning '{row.fails_with}':\n{p.stderr[:600]}")
        return
    assert p.returncode == 0, f"compile:\n{p.stderr[:1200]}"

    syms = undefined_symbols(nm, obj)
    missing = [w for w in row.want if w not in syms]
    assert not missing, f"missing references {missing}"
    unexpected = [f for f in row.forbid if f in syms]
    assert not unexpected, f"unexpected references {unexpected}"
    stray = sorted(s for s in syms
                   if (s.startswith(("cblas_", "LAPACKE_")) and s not in row.want)
                   or (s.startswith(("blasius_cblas_", "blasius_LAPACKE_")) and s not in row.want))
    # i?amax is called in some rows; it is not in `want` by design.
    stray = [s for s in stray if "idamax" not in s]
    assert not stray, f"stray references {stray}"

    p = run([compiler, str(obj), str(fake_object), "-o", str(exe)])
    assert p.returncode == 0, f"link: {p.stderr[:400]}"
    rc = run([str(exe)]).returncode
    assert rc == 0, f"run returned {rc} (bit 1/2: ddot, 4/8: dgesv, 16: idamax)"
