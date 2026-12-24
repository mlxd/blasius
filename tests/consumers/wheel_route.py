# SPDX-License-Identifier: Apache-2.0
"""Consumer stand-ins over the installed `blasius` wheel.

The wheel route of tests/consumers (CTest labels `python` and `consumer`): the
stand-ins find libblasius only through the Python package, as Consumers find
scipy-openblas32 today (docs/findings/consumer-call-patterns.md). It reuses
the wheel that the python.wheel_build fixture built (its state file, --state),
installs it into a fresh venv of its own, and never touches the BLASius build
or source tree beyond reading the stand-in sources. Each test below is one
CTest test: python.consumers_<name> runs `pytest wheel_route.py::test_<name>`,
with the options of conftest.py.

    setup              fresh venv + the wheel; the `linked` kernels (no BLAS)
                       and program library, linked the way a JIT compiler
                       links a generated program (-L<lib dir>
                       -Wl,-rpath,<lib dir> -lblasius -lconsumer_kernels,
                       --disable-new-dtags, --no-as-needed); the `loaded`
                       loader installed in site-packages with RUNPATH
                       $ORIGIN/../blasius/lib
    linked             what the program and kernels need and bind; ctypes.CDLL
                       (RTLD_LOCAL) of the program runs the 44 routines in both
                       layouts; the comparison runs, or skips cleanly
    loaded             ?heev_work through dlopen of blasius.get_library() and
                       of the bare SONAME (the loader's own RUNPATH)
    coexistence        both stand-ins and blasius in one process: one
                       libblasius (dladdr), no duplicate-instance Warning
    coexistence_numpy  the same with numpy imported (and used) first: numpy's
                       ILP64 OpenBLAS changes no result. numpy is optional
                       (taken from the tooling venv when it has one): Skipped
                       when it is not importable in the test venv, or when
                       --lgpl-deps is refuse (numpy's x86_64 wheel bundles
                       libquadmath, LGPL without a runtime exception)
    macos_accelerate   macOS only: `linked` on Accelerate via a Consumer default
    macos_tbd          macOS only: -lblasius through the Mach-O .tbd shim

A check that cannot run here skips with a reason that CTest's
SKIP_REGULAR_EXPRESSION matches, so CTest reports it Skipped.
"""

from __future__ import annotations

import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "python"))
import object_files  # noqa: E402
import wheel_check as wc  # noqa: E402  (the shared helpers of the python label)

skip, run = wc.skip, wc.run

STATE = "consumers.json"


def load(work: Path) -> dict:
    p = work / STATE
    assert p.exists(), f"{p} is missing: python.consumers_setup did not run"
    return json.loads(p.read_text())


def env_for(st: dict, numpy: bool = False) -> dict:
    env = wc.child_env(OPENBLAS_NUM_THREADS="1")
    if numpy and st.get("numpy_path"):
        env["PYTHONPATH"] = st["numpy_path"]
    return env


# ---- setup ------------------------------------------------------------------

HELPERS = ("import blasius, json; print(json.dumps({'lib_dir': blasius.get_lib_dir(), "
           "'library': blasius.get_library()}))")


def test_setup(a) -> None:
    wst = json.loads(Path(a.state).read_text())
    work = Path(a.work)
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    py = wc.make_venv(Path(sys.executable), work / "venv")
    run([py, "-m", "pip", "install", "--no-index", "--no-deps", wst["wheel"]], env=wc.child_env())
    site = wc.site_packages(py)
    h = json.loads(run([py, "-c", HELPERS], env=wc.child_env()).strip().splitlines()[-1])
    lib_dir, library = h["lib_dir"], h["library"]
    soname = Path(library).name
    darwin = sys.platform == "darwin"
    std = ["-std=c++20", "-O2", "-fPIC", "-Wall", "-Wextra"]

    # linked: the kernels link no BLAS (undefined blasius_ symbols).
    kdir = work / "linked" / "lib"
    kdir.mkdir(parents=True)
    kernels = kdir / ("libconsumer_kernels.dylib" if darwin else "libconsumer_kernels.so")
    undefined = ["-undefined", "dynamic_lookup"] if darwin else []
    run([a.cxx, *std, "-shared", *undefined, HERE / "linked" / "kernels.cpp", "-o", kernels])
    # The program: compiled, then linked the way a JIT compiler links one.
    pdir = work / "linked" / "program"
    pdir.mkdir(parents=True)
    obj = pdir / "program.o"
    run([a.cxx, *std, "-c", HERE / "linked" / "program.cpp", "-o", obj])
    program = pdir / ("libconsumer_program.dylib" if darwin else "libconsumer_program.so")
    link = [f"-L{lib_dir}", f"-Wl,-rpath,{lib_dir}", f"-L{kdir}", f"-Wl,-rpath,{kdir}"]
    if not darwin:
        link += ["-Wl,--disable-new-dtags", "-Wl,--no-as-needed"]
    run([a.cxx, "-shared", obj, *link, "-lblasius", "-lconsumer_kernels", "-ldl", "-o", program])

    # loaded: the loader in site-packages, RUNPATH into the blasius package.
    ldir = site / "loaded_standin"
    ldir.mkdir()
    loader = ldir / ("libloaded_standin.dylib" if darwin else "libloaded_standin.so")
    origin = "@loader_path" if darwin else "$ORIGIN"
    rp = [f"-Wl,-rpath,{origin}/../blasius/lib"] + ([] if darwin else ["-Wl,--enable-new-dtags"])
    run([a.cxx, *std, "-shared", f'-DCONSUMER_BLAS_SONAME="{soname}"', HERE / "loaded" / "loader.cpp", *rp, "-ldl",
         "-o", loader])

    # numpy for coexistence_numpy, optional: from the tooling venv when it has
    # one (as the python label takes its opt-in packages from there).
    numpy_path = ""
    if importlib.util.find_spec("numpy") is not None:
        numpy_path = str(wc.linked_dists(work / "numpy", ["numpy"]))
    st = {"python": str(py), "site": str(site), "lib_dir": lib_dir, "library": library, "soname": soname,
          "version": wst["version"], "kernels": str(kernels), "program": str(program), "loader": str(loader),
          "numpy_path": numpy_path}
    (work / STATE).write_text(json.dumps(st, indent=1))
    print(json.dumps(st, indent=1))


# ---- linked -----------------------------------------------------------------

LINKED_PROBE = r"""
import ctypes, os, sys
prog = ctypes.CDLL(sys.argv[1])  # RTLD_LOCAL, as the pattern loads a program
prog.linked_run.argtypes = [ctypes.c_char_p]
rc = prog.linked_run(sys.argv[2].encode() if len(sys.argv) > 2 else None)
from object_files import mapped
print("MAPS " + "|".join(m for m in mapped() if "libblasius" in m))
sys.exit(1 if rc else 0)
"""


def test_linked(a) -> None:
    st = load(Path(a.work))
    needed = object_files.needed(st["program"], a.readelf)
    kernels = Path(st["kernels"]).name
    assert st["soname"] in needed, f"program NEEDED {needed} lacks {st['soname']}"
    assert any(Path(n).name == kernels for n in needed), f"program NEEDED {needed} lacks {kernels}"
    assert not any(wc.PROVIDER_RE.search(n) for n in needed), f"program needs a provider: {needed}"
    if not object_files.DARWIN:
        dyn = run([a.readelf, "-dW", st["program"]])
        assert "(RPATH)" in dyn and "(RUNPATH)" not in dyn, f"program must carry DT_RPATH, not RUNPATH:\n{dyn}"
    rpath = object_files.search_paths(st["program"], a.readelf)
    assert st["lib_dir"] in rpath, f"program search path {rpath} lacks {st['lib_dir']}"
    print(f"program: needs {st['soname']} and {kernels}; search path {rpath}")

    bad = re.compile(r"scipy_\w+|cblas_\w+|LAPACKE_\w+|\w+_")
    for f in (st["program"], st["kernels"]):
        defined, undefined = object_files.symbols(f, a.readelf)
        found = [n for n in sorted(defined | undefined) if bad.fullmatch(n) and not n.startswith(("_", "blasius_"))]
        assert not found, f"{f} references scipy_ or plain BLAS names: {found}"
    kneeds = object_files.needed(st["kernels"], a.readelf)
    assert not any("libblasius" in n or wc.PROVIDER_RE.search(n) for n in kneeds), f"the kernels link a BLAS: {kneeds}"
    und = [n for n in object_files.symbols(st["kernels"], a.readelf)[1] if n.startswith("blasius_")]
    assert len(und) == 52, f"the kernels should leave 52 blasius_ routines undefined, found {len(und)}"
    print("no scipy_ or plain BLAS references; the kernels link no BLAS and leave 52 blasius_ names undefined")

    compare = a.compare if a.compare and Path(a.compare).exists() else ""
    out = run([st["python"], "-c", object_files.PROBE_PRELUDE + LINKED_PROBE, st["program"], compare], env=env_for(st))
    assert "SUMMARY linked routines=44 layouts=2 failures=0" in out, f"the linked stand-in failed:\n{out}"
    assert wc.DUPLICATE_WARNING not in out, f"duplicate-instance Warning:\n{out}"
    maps = [m for m in re.search(r"^MAPS (.*)$", out, re.M).group(1).split("|") if Path(m).name.startswith("libblasius.")]
    want = str(Path(st["library"]).resolve())
    assert [str(Path(m).resolve()) for m in maps] == [want], f"libblasius mapped from {maps}, expected [{want}]"
    if compare:
        assert "COMPARE done: 40 groups" in out, f"the comparison did not run:\n{out}"
    else:
        assert "COMPARE skipped" in out, f"the comparison did not skip:\n{out}"
    print("\n".join(ln for ln in out.splitlines() if not ln.startswith(("VALUE", "PASS", "COMPARE PASS"))))
    # A missing comparison provider is a clean skip.
    out = run([st["python"], "-c", object_files.PROBE_PRELUDE + LINKED_PROBE, st["program"], str(Path(a.work) / "absent" / "libopenblas.so.0")],
              env=env_for(st))
    assert "COMPARE skipped: no comparison provider at" in out and "failures=0" in out, (
        f"a missing comparison provider did not skip cleanly:\n{out}")
    print("44 routines x 2 layouts pass through the wheel route; a missing comparison provider skips cleanly")


# ---- loaded -----------------------------------------------------------------

LOADED_PROBE = r"""
import ctypes, sys
mode, loader, compare = sys.argv[1], sys.argv[2], sys.argv[3]
from object_files import mapped
def blasius_maps():
    return [p for p in mapped() if "libblasius" in p]
if mode == "path":
    import blasius
    path = blasius.get_library().encode()
else:
    path = None  # the bare SONAME; blasius is not imported, so nothing is loaded yet
    assert not blasius_maps(), blasius_maps()
lib = ctypes.CDLL(loader)
lib.loaded_run.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
rc = lib.loaded_run(path, compare.encode() or None)
print("MAPS " + "|".join(blasius_maps()))
sys.exit(1 if rc else 0)
"""


def test_loaded(a) -> None:
    st = load(Path(a.work))
    needed = object_files.needed(st["loader"], a.readelf)
    assert not any("libblasius" in n or wc.PROVIDER_RE.search(n) for n in needed), f"the loader links a BLAS: {needed}"
    rpath = object_files.search_paths(st["loader"], a.readelf)
    assert rpath == [f"{object_files.ORIGIN}/../blasius/lib"], f"the loader's search path is {rpath}"
    print(f"loader: no BLAS linked; search path {rpath[0]}")
    compare = a.compare if a.compare and Path(a.compare).exists() else ""
    want = str(Path(st["library"]).resolve())
    for mode, opened in (("path", st["library"]), ("soname", st["soname"])):
        out = run([st["python"], "-c", object_files.PROBE_PRELUDE + LOADED_PROBE, mode, st["loader"], compare], env=env_for(st))
        assert f"LOADED {opened}\n" in out, f"{mode}: expected LOADED {opened}:\n{out}"
        assert "SUMMARY loaded routines=2 failures=0" in out, f"{mode}: ?heev_work failed:\n{out}"
        assert wc.DUPLICATE_WARNING not in out, f"{mode}: duplicate-instance Warning:\n{out}"
        maps = [m for m in re.search(r"^MAPS (.*)$", out, re.M).group(1).split("|")
                if Path(m).name.startswith("libblasius.")]
        assert [str(Path(m).resolve()) for m in maps] == [want], f"{mode}: libblasius mapped from {maps}"
        if compare:
            assert "COMPARE done" in out, f"{mode}: the comparison did not run:\n{out}"
        print(f"dlopen({opened}): cheev_work and zheev_work pass; libblasius mapped once from the wheel")
        print("\n".join(ln for ln in out.splitlines() if ln.startswith(("LOADED", "COMPARE", "SUMMARY"))))


# ---- coexistence ------------------------------------------------------------

COEXIST_PROBE = r"""
import ctypes, json, sys
numpy_first, program, loader = sys.argv[1] == "1", sys.argv[2], sys.argv[3]
if numpy_first:
    import numpy
    numpy.linalg.eigh(numpy.diag([1.0, 2.0, 3.0]))  # loads numpy's own OpenBLAS
import blasius
ld = ctypes.CDLL(loader)
ld.loaded_run.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
ld.loaded_bound_symbol.restype = ctypes.c_void_p
prog = ctypes.CDLL(program)
prog.linked_run.argtypes = [ctypes.c_char_p]
prog.linked_bound_symbol.restype = ctypes.c_void_p
rc = ld.loaded_run(blasius.get_library().encode(), None) + prog.linked_run(None)

class DlInfo(ctypes.Structure):
    _fields_ = [("fname", ctypes.c_char_p), ("fbase", ctypes.c_void_p),
                ("sname", ctypes.c_char_p), ("saddr", ctypes.c_void_p)]
libc = ctypes.CDLL(None)
libc.dladdr.argtypes = [ctypes.c_void_p, ctypes.POINTER(DlInfo)]
def where(addr):
    info = DlInfo()
    assert addr and libc.dladdr(addr, ctypes.byref(info)), addr
    return info.fname.decode(), (info.sname or b"").decode()
from object_files import mapped
maps = mapped()
print("RESULT " + json.dumps({"rc": rc, "linked": where(prog.linked_bound_symbol()),
                              "loaded": where(ld.loaded_bound_symbol()), "maps": maps}))
"""


def coexist(a, st: dict, numpy_first: bool) -> tuple[dict, dict]:
    p = subprocess.run([st["python"], "-c", object_files.PROBE_PRELUDE + COEXIST_PROBE, "1" if numpy_first else "0", st["program"],
                           st["loader"]], env=env_for(st, numpy=numpy_first),
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    label = "numpy first" if numpy_first else "no numpy"
    assert p.returncode == 0, f"{label}: the coexistence probe failed:\n{p.stdout}\n{p.stderr}"
    r = json.loads(re.search(r"^RESULT (.*)$", p.stdout, re.M).group(1))
    assert r["rc"] == 0, f"{label}: a stand-in failed:\n{p.stdout}"
    assert wc.DUPLICATE_WARNING not in p.stderr + p.stdout, f"{label}: duplicate-instance Warning:\n{p.stderr}"
    want = str(Path(st["library"]).resolve())
    libs = [m for m in r["maps"] if Path(m).name.startswith("libblasius.")]
    assert [str(Path(m).resolve()) for m in libs] == [want], f"{label}: libblasius mappings {libs}, expected [{want}]"
    lnk, ld = (str(Path(r[k][0]).resolve()) for k in ("linked", "loaded"))
    assert lnk == ld == want, f"{label}: dladdr gives linked {lnk}, loaded {ld}, expected {want}"
    assert r["linked"][1] == "blasius_LAPACKE_dgetrf" and r["loaded"][1] == "blasius_LAPACKE_cheev_work", (
        f"{label}: dladdr names {r['linked'][1]}, {r['loaded'][1]}")
    print(f"{label}: one libblasius ({want}); dladdr of both stand-ins' bindings agrees; no duplicate Warning")
    values = {}
    for ln in p.stdout.splitlines():
        if ln.startswith("VALUE "):
            key, _, val = ln[6:].rpartition(" ")
            values[key] = val
    return r, values


def test_coexistence(a) -> None:
    st = load(Path(a.work))
    _, values = coexist(a, st, numpy_first=False)
    assert len(values) == 84, f"expected 84 VALUE lines (80 linked, 4 loaded), got {len(values)}"


NUM = re.compile(r"[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?|[-+]?(?:inf|nan)")


def test_coexistence_numpy(a) -> None:
    if a.lgpl_deps == "refuse":
        skip("BLASIUS_LGPL_DEPS=refuse: numpy is optional and its x86_64 wheel bundles libquadmath "
             "(LGPL without a runtime exception), so the numpy-first case is not run")
    st = load(Path(a.work))
    probe = subprocess.run([st["python"], "-c", "import numpy"], env=env_for(st, numpy=True),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if probe.returncode != 0:
        skip("numpy is optional and not importable in the consumer test venv (the tooling venv has none to "
             "lend); the numpy-first coexistence case is not run")
    _, base = coexist(a, st, numpy_first=False)
    r, with_numpy = coexist(a, st, numpy_first=True)
    own = [m for m in r["maps"] if "scipy_openblas64" in Path(m).name]
    if sys.platform == "darwin" and not own:
        # numpy's wheels for macOS 14 and newer use Accelerate, which macOS maps into every process:
        # what counts is that numpy's own module is loaded and links it.
        linalg = [m for m in r["maps"] if Path(m).name.startswith("_umath_linalg")]
        own = ["Accelerate"] if linalg and "/Accelerate.framework/" in run(["otool", "-L", linalg[0]]) else []
    assert own, f"numpy's own BLAS is not mapped; the numpy-first case proves nothing: {r['maps']}"
    assert base.keys() == with_numpy.keys(), "the two runs report different routines"
    worst = 0.0
    for key, val in base.items():
        x = [float(t) for t in NUM.findall(val)]
        y = [float(t) for t in NUM.findall(with_numpy[key])]
        assert len(x) == len(y), f"{key}: {val} vs {with_numpy[key]}"
        for u, v in zip(x, y):
            tol = (1e-5 if key[0] in "sc" else 1e-12) * max(1.0, abs(u))
            assert abs(u - v) <= tol, f"{key}: {u} vs {v} with numpy imported first"
            worst = max(worst, abs(u - v))
    print(f"numpy's {Path(own[0]).name} mapped; {len(base)} results unchanged (largest difference {worst:g})")


# ---- macOS only -------------------------------------------------------------

MAC_ACCELERATE_PROBE = r"""
import ctypes, sys
import blasius
# On macOS arm64 the pattern uses Accelerate; on BLASius it states that as a
# Consumer default rather than linking a LAPACKE shim of its own.
blasius.default_provider(blasius.dense_lp64, name="accelerate")
prog = ctypes.CDLL(sys.argv[1])
prog.linked_run.argtypes = [ctypes.c_char_p]
rc = prog.linked_run(None)
from object_files import mapped
images = mapped()
print("ACCELERATE " + str(any("Accelerate" in i or "vecLib" in i for i in images)))
sys.exit(1 if rc else 0)
"""


def test_macos_accelerate(a) -> None:
    if sys.platform != "darwin":
        skip("Accelerate is on macOS only")
    st = load(Path(a.work))
    out = run([st["python"], "-c", object_files.PROBE_PRELUDE + MAC_ACCELERATE_PROBE, st["program"]], env=env_for(st))
    assert "SUMMARY linked routines=44 layouts=2 failures=0" in out, f"linked on Accelerate failed:\n{out}"
    assert "ACCELERATE True" in out, f"Accelerate was not loaded:\n{out}"
    print("the linked stand-in passes on Accelerate selected by a Consumer default")


def test_macos_tbd(a) -> None:
    if sys.platform != "darwin":
        skip("the .tbd shim is for Mach-O linkers only")
    st = load(Path(a.work))
    assert (Path(st["lib_dir"]) / "libblasius.tbd").is_file(), "the wheel has no libblasius.tbd"
    out = run(["otool", "-L", st["program"]])
    real = Path(st["library"]).name
    assert real in out, f"the program does not load {real} (linked through libblasius.tbd):\n{out}"
    out = run([st["python"], "-c", object_files.PROBE_PRELUDE + LINKED_PROBE, st["program"]],
              env=env_for(st))
    assert "SUMMARY linked routines=44 layouts=2 failures=0" in out, f"the linked stand-in failed:\n{out}"
    print(f"-lblasius resolved through libblasius.tbd to {real}; the linked stand-in passes")
