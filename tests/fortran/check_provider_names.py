# SPDX-License-Identifier: Apache-2.0
"""Which routines of the Fortran table a provider has, what a call to one it lacks does, and the
routines that not every provider has with the same arguments."""

import json
import re
import signal
import subprocess
import sys
from pathlib import Path

import links
import pytest

TABLE = Path(__file__).resolve().parents[2] / "include" / "blasius" / "fortran_functions.inc"

# Compiled into the Shipped baseline but not exported: they are not on OpenBLAS's own export list.
NOT_IN_BASELINE = {
    *(f"{p}laqz{n}" for p in "sdcz" for n in range(4)), "slaqz4", "dlaqz4",
    *(f"{p}larf1{side}" for p in "sdcz" for side in "fl"),
    "sroundup_lwork", "droundup_lwork",
}
# What Accelerate of macOS 15 lacks; a later one may have more.
NOT_IN_ACCELERATE = {
    *(f"{p}{name}" for p in "sdcz" for name in ("gemmtr", "larf1f", "larf1l")),
    "sroundup_lwork", "droundup_lwork", "scabs1", "dcabs1", "second", "dsecnd", "lsame", "xerbla_array",
}
# PR_SET_DUMPABLE off: a system core handler ignores the core size limit.
CALL = """
import ctypes, sys
if sys.platform == "linux":
    ctypes.CDLL(None).prctl(4, 0, 0, 0, 0)
f = ctypes.CDLL(sys.argv[1])[sys.argv[2]]
f.restype = ctypes.c_double
print(f(ctypes.byref(getattr(ctypes, sys.argv[3])(100))))
"""
# (1+2i)/(3+4i) and the letter of BLAST_TRANS, which come back in ways of their own: a COMPLEX result
# depends on the provider's compiler, and MKL's convention is not the one callers get.
RESULTS = """
import ctypes, sys
lib = ctypes.CDLL(sys.argv[1])
tail, integer = sys.argv[2], getattr(ctypes, sys.argv[3])
for name, real in (("cladiv", ctypes.c_float), ("zladiv", ctypes.c_double)):
    pair = type("pair", (ctypes.Structure,), {"_fields_": [("re", real), ("im", real)]})
    f = lib[f"blasius_{name}{tail}"]
    f.restype = pair
    z = f(ctypes.byref(pair(1, 2)), ctypes.byref(pair(3, 4)))
    print(f"{z.re:.6f} {z.im:.6f}")
text = ctypes.create_string_buffer(1)
lib[f"blasius_chla_transtype{tail}"](text, ctypes.c_size_t(1), ctypes.byref(integer(112)))
print(text.raw.decode())
"""
# The first panel of an Aasen factorisation of a fixed 6 by 6 matrix, as ?SYTRF_AA and ?HETRF_AA start
# it. The last argument says what follows the ten arguments of LAPACK 3.12.1. Prints the pivots of
# the panel, the factors and INFO, which was 12345. oneMKL leaves numbers of its own behind the pivots.
PANEL = """
import ctypes, json, random, sys
library, symbol, routine, integer, *extra = sys.argv[1:]
integer = getattr(ctypes, integer)
real, parts = ctypes.c_float if routine[0] in "sc" else ctypes.c_double, 2 if routine[0] in "cz" else 1
n, random = 6, random.Random(1)
a = (real * (n * n * parts))()
for row in range(n):
    for column in range(row + 1):
        for part in range(parts):
            value = random.uniform(-1, 1) + (4 if row == column else 0)
            a[(column * n + row) * parts + part] = 0 if part and row == column and "he" in routine else value
h, work, pivots, info = (real * len(a))(), (real * len(a))(), (integer * n)(), integer(12345)
h[:n * parts] = a[:n * parts]
number = lambda value: ctypes.byref(integer(value))
more = {"length": ctypes.c_size_t(1), "info": ctypes.byref(info)}
f = ctypes.CDLL(library)[symbol]
f.restype = None
f(b"L", number(1), number(n), number(3), a, number(n), pivots, h, number(n), work, *(more[e] for e in extra))
print(json.dumps([list(pivots)[1:4], list(a), info.value]))
"""


@pytest.fixture(scope="module")
def o(request) -> dict:
    return links.options(request)


@pytest.fixture(scope="module")
def missing(o) -> set[str]:
    """The table's routines without a symbol in the provider's library."""
    names = re.findall(r"^BL_FORTRAN\([A-Z_]+, ([a-z0-9_]+)\)$", TABLE.read_text(), re.M)
    assert len(names) == 2089
    if o["provider"] == "accelerate":
        return {n for n in names if links.accelerate_name(o, n) is None}
    symbols = links.symbols(o, o["provider_lib"], "defined")
    prefix = f"blasius_{o['width']}_" if o["provider"] == "baseline" else ""
    tail = "_64_" if o["provider"] == "mkl" and o["width"] == "ilp64" else "_"
    return {n for n in names if f"{prefix}{n}{tail}" not in symbols}


def test_what_the_provider_lacks(o, missing):
    print(f"{o['provider']} {o['width']} lacks {len(missing)} of 2089 routines: {' '.join(sorted(missing))}")
    if o["provider"] == "baseline":
        assert missing == NOT_IN_BASELINE, "update NOT_IN_BASELINE and docs/API_FORTRAN.md, \"Calling from Fortran\""
    if o["provider"] == "accelerate":
        assert missing <= NOT_IN_ACCELERATE, "update NOT_IN_ACCELERATE and docs/PROVIDERS.md"


def test_complex_and_character_results(o):
    wide = o["width"] == "ilp64"
    p = links.run([sys.executable, "-I", "-B", "-c", RESULTS, o["blasius"], "_64_" if wide else "_",
                   "c_int64" if wide else "c_int32"], env={**links.ENV, **links.choice(o)})
    assert p.stdout.split("\n")[:3] == ["0.440000 0.080000", "0.440000 0.080000", "T"], p.stdout + p.stderr


@pytest.mark.parametrize("routine", ["slasyf_aa", "dlasyf_aa", "clasyf_aa", "zlasyf_aa", "clahef_aa", "zlahef_aa"])
def test_the_panels_of_aasens_method(o, routine):
    """oneMKL has an INFO at the end of these, as LAPACK 3.7.0 had. Its 64-bit interface leaves it
    alone, and its 32-bit one writes to it, wherever that is. A program calls them as LAPACK 3.12.1 has
    them, and gets what a call in the provider's own form gives."""
    wide = o["width"] == "ilp64"
    env = {**links.ENV, **links.choice(o)}

    def call(library, symbol, *extra) -> tuple[list, list, int]:
        p = links.run([sys.executable, "-I", "-B", "-c", PANEL, library, symbol, routine, "c_int64" if wide else "c_int32", *extra],
                      env=env)
        return json.loads(p.stdout)

    own = {"baseline": f"blasius_{o['width']}_{routine}_", "mkl": f"{routine}_64_" if wide else f"{routine}_"}.get(
        o["provider"], f"{routine}_")
    if o["provider"] == "accelerate":
        own = links.accelerate_name(o, routine)
    has_info = o["provider"] == "mkl"
    pivots, factors, info = call(o["provider_lib"], own, *(["info", "length"] if has_info else ["length"]))
    assert info == (0 if has_info and not wide else 12345), "the provider's form of the routine is not the expected one"
    assert max(pivots) > 2, "no rows were exchanged"

    entry = f"blasius_{routine}_64_" if wide else f"blasius_{routine}_"
    # As Fortran calls it, as most C callers do, and in oneMKL's form, whose INFO keeps its value.
    for extra in (["length"], [], ["info", "length"]):
        got = call(o["blasius"], entry, *extra)
        assert got == [pivots, pytest.approx(factors, rel=1e-4, abs=1e-5), 12345], extra


def test_a_routine_neither_provider_has_aborts_with_its_name(o, missing):
    name = "blasius_droundup_lwork_" + ("64_" if o["width"] == "ilp64" else "")
    integer = "c_int64" if o["width"] == "ilp64" else "c_int32"
    env = {**links.ENV, **links.choice(o), "BLASIUS_ON_MISSING": "baseline"}
    p = subprocess.run([sys.executable, "-I", "-B", "-c", CALL, str(o["blasius"]), name, integer], env=env, text=True,
                       capture_output=True)
    if "droundup_lwork" not in missing:
        assert (p.returncode, p.stdout) == (0, "100.0\n"), p.stderr
        return
    assert p.returncode == -signal.SIGABRT, p.stdout + p.stderr
    assert re.search(r"^blasius\[error\].*droundup_lwork", p.stderr, re.M), p.stderr
