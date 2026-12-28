# SPDX-License-Identifier: Apache-2.0
"""Build the `blasius` wheel and check it (CTest label `python`).

Run with pytest by tests/python/CMakeLists.txt with the repo tooling venv's
interpreter, which holds the pinned pytest, scikit-build-core and nanobind.
Each test below is one CTest test: python.<name> runs
`pytest wheel_check.py::test_<name>` (a `-` in the name is `_`; the bindings
and threadpoolctl cases are parameters, `test_bindings[<case>]`), with the
options of conftest.py. `build` is the CTest fixture the others need.

    build          pip wheel the source tree (no build isolation, tooling from
                   the venv), then install the wheel into a fresh venv
    contents       the wheel's tag and files: one real libblasius.so.0.N, the
                   -lblasius shims, both Shipped baseline files, the headers,
                   the CMake package, the extension, no symlinks
    import         in the fresh venv: __version__ == blasius_version(),
                   libblasius mapped from the wheel, RTLD_LOCAL, no provider
    readelf        the extension needs libblasius and has a relative search path
    consumers      the four helpers, and the C and CMake Consumers against them
    extension      a Consumer extension wheel (blasius_wheel_rpath) shares the
                   one libblasius
    rpath          blasius_wheel_rpath from the installed package: the rpath per
                   INSTALL_DIR, and configure fails for one that climbs out
    pin-library    blasius_add_adapter_pin_library from the installed package
                   (find_package through get_cmake_dir()): a project builds a
                   pin library, and adapter_pin_libs loads it as a working slot
    info           `blasius info`, the installed console script, agrees with
                   blasius.explain() and reports a missing provider
    info-mkl       `blasius info` lists a oneMKL that pip installed (a stand-in),
                   and uses it only when `mkl` is named
    bench          `blasius bench` ranks against the wheel's Shipped baseline
    free-threaded  build and import the free-threaded wheel with the GIL off
                   (and record its venv for `bindings --kind ft`)
    bindings       one test of bindings_check.py (the Python API against the
                   fixture providers) in the abi3 wheel's venv, or with
                   --kind ft the free-threaded one's
    threadpoolctl  one test of threadpoolctl_check.py (the controller for
                   libblasius) with the threadpoolctl --tpc under test;
                   threadpoolctl-install fetches that version into its own
                   directory (pip --target)
    run            one test of run_check.py: `python -m blasius run`, with the same two wheels
    dropin         one test of dropin_check.py: blasius.dropin with the NumPy and
                   SciPy wheels that dropin-install fetches
    dropin-suite   the linear algebra test suites inside those two wheels, through
                   BLASius on one provider, against the same suites without it
                   (dropin-suite-direct)
    stub           python/blasius/_blasius.pyi equals nanobind.stubgen's
                   output for the installed extension (tools/gen_python_stub.py)
    stub-planted   the same check rejects a stub with one edited line
    doctest        every Python docstring and Markdown example runs under
                   doctest in the wheel's venv (doctest_check.py)
    doctest-planted  the same check rejects a broken example, and a +SKIP
                   with no reason

`build` and `free-threaded` install the pinned pytest
(tools/ci/requirements-dev.txt) into the wheel's venv, where the inner tests
run, one pytest process per test: offline, from a wheelhouse under --work that
tools/ci/bootstrap.py fills once per build directory. A check that cannot run
here, or whose inner test skipped, skips with a reason that CTest's
SKIP_REGULAR_EXPRESSION matches, so CTest reports it Skipped. Standard library and pytest.
"""

from __future__ import annotations

import importlib.metadata
import json
import os
import platform
import re
import shutil
import stat
import subprocess
import sys
import sysconfig
import tomllib
import zipfile
from email.parser import Parser
from pathlib import Path
from xml.etree import ElementTree

import pytest
from packaging.requirements import Requirement

sys.path.insert(0, str(Path(__file__).resolve().parent))
import object_files  # noqa: E402  (beside this file)

TOOLING = ("scikit-build-core", "nanobind", "packaging", "pathspec")
PROVIDER_RE = re.compile(r"openblas|mkl_|libblis|flexiblas|armpl|nvpl|libblas\.|liblapack|libcblas|lapacke", re.I)
DUPLICATE_WARNING = "loaded twice"


HERE = Path(__file__).resolve().parent
# The prefix of every skip reason: the tests' CTest SKIP_REGULAR_EXPRESSION.
SKIP_TAG = "BLASIUS_SKIP"
# How an inner test runs in a wheel's venv: the process a plain script would
# have (no output capture, no logging handlers or warning filters of pytest's).
INNER_PYTEST = ["-B", "-m", "pytest", "-s", "-p", "no:logging", "-p", "no:warnings"]


def skip(reason: str) -> None:
    pytest.skip(f"{SKIP_TAG}: {reason}")


def need_tooling() -> None:
    """Skip unless the pinned build tooling is in this venv."""
    missing = [n for n in TOOLING if not _has(n)]
    if missing:
        skip(f"{', '.join(missing)} not in the tooling venv ({sys.prefix}); run /usr/bin/python3 tools/ci/bootstrap.py")


def cases(script: str) -> list[str]:
    """The test names of an inner test file, read without importing it (it imports blasius).
    log_child is a child process of log_stderr, not a case of its own."""
    names = re.findall(r"^def test_(\w+)\(", (HERE / script).read_text(), re.M)
    return [n for n in names if n != "log_child"]


def run_inner(cmd: list, env: dict, cwd: Path, what: str) -> None:
    """Run one inner pytest node; skip when it skipped, fail when it failed."""
    print(f"+ {' '.join(f'{k}={v}' for k, v in env.items() if k.startswith(('BLASIUS_', 'PYTHONPATH', 'LD_')))} "
          + " ".join(str(c) for c in cmd), flush=True)
    p = subprocess.run([str(c) for c in cmd], env=env, cwd=cwd, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True)
    print(p.stdout)
    skipped = re.findall(r"^SKIPPED \[\d+\] \S+:\d+: (.*)$", p.stdout, re.M)
    if p.returncode == 0 and skipped and not re.search(r"\b\d+ passed\b", p.stdout):
        pytest.skip(skipped[0])
    assert p.returncode == 0, f"{what} failed with {p.returncode}"


def install_pytest(py: Path, src: Path, work: Path) -> None:
    """The pinned pytest into the venv of `py`, offline from <work>/pytest-wheels.

    tools/ci/bootstrap.py reads the pin from requirements-dev.txt and fetches
    it with its dependencies into that wheelhouse once per build directory;
    every venv then installs from it with --no-index.
    """
    import importlib.util
    spec = importlib.util.spec_from_file_location("blasius_bootstrap_tool", src / "tools" / "ci" / "bootstrap.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    house = work / "pytest-wheels"
    try:
        pin = mod.wheelhouse(house)
    except subprocess.CalledProcessError:
        skip(f"could not fetch the pinned pytest into {house} (offline, with nothing in pip's cache?)")
    run([py, "-m", "pip", "install", "--quiet", "--disable-pip-version-check", "--no-index",
         "--find-links", house, pin], env=child_env())


def run(cmd: list, *, env: dict | None = None, cwd: Path | None = None, expect_fail: bool = False) -> str:
    print("+ " + " ".join(str(c) for c in cmd), flush=True)
    p = subprocess.run([str(c) for c in cmd], env=env, cwd=cwd, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True)
    if expect_fail:
        if p.returncode == 0:
            print(p.stdout)
            pytest.fail(f"expected failure, but it succeeded: {cmd}")
        return p.stdout
    if p.returncode != 0:
        print(p.stdout)
        pytest.fail(f"command failed ({p.returncode}): {cmd}")
    return p.stdout


def child_env(**extra: str) -> dict:
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("PYTHON", "BLASIUS_", "__BLASIUS_", "VIRTUAL_ENV", "LD_PRELOAD", "LD_LIBRARY_PATH"))}
    env.update(extra)
    return env


def venv_python(venv: Path) -> Path:
    return venv / "bin" / "python"


def site_packages(python: Path) -> Path:
    out = run([python, "-c", "import sysconfig; print(sysconfig.get_paths()['platlib'])"], env=child_env())
    return Path(out.strip().splitlines()[-1])


def tooling_dir(work: Path) -> Path:
    """A directory with only the pinned build tooling from this venv, for
    PYTHONPATH in another interpreter (a fresh venv, a free-threaded one).
    All four are pure Python."""
    return linked_dists(work / "tooling", TOOLING)


def linked_dists(d: Path, names) -> Path:
    """A directory holding symlinks to the top-level packages of the
    distributions `names` installed in this venv, for PYTHONPATH."""
    if d.exists():
        shutil.rmtree(d)
    d.mkdir(parents=True)
    for name in names:
        dist = importlib.metadata.distribution(name)
        # Top-level packages and modules, and the .dist-info directory.
        tops = {f.parts[0] for f in dist.files or () if f.parts[0] not in ("..", "bin")
                and not f.parts[0].endswith(".pth")}
        for top in tops:
            src = Path(dist.locate_file(top))
            if src.exists() and not (d / top).exists():
                (d / top).symlink_to(src)
    return d


def state_path(work: Path, kind: str) -> Path:
    return work / f"{kind}.json"


def load_state(work: Path, kind: str = "abi3") -> dict:
    p = state_path(work, kind)
    assert p.exists(), f"{p} is missing: the python.wheel_build fixture did not run"
    return json.loads(p.read_text())


def soversion_of(version: str) -> str:
    major, minor, _ = version.split(".", 2)
    return f"{major}.{minor}"


def pip_version(version: str) -> str:
    """How a file name and pip spell `version`: a development build is 0.N.P-dev here, 0.N.P.dev0 there."""
    return version.removesuffix("-dev") + (".dev0" if version.endswith("-dev") else "")


def lib_name(soversion: str) -> str:
    return f"libblasius.{soversion}.dylib" if sys.platform == "darwin" else f"libblasius.so.{soversion}"


def baseline_ok(d: str) -> bool:
    return bool(d) and all((Path(d) / f"libblasius_openblas_{w}{shlib_suffix()}").is_file() for w in ("lp64", "ilp64"))


def shlib_suffix() -> str:
    return ".dylib" if sys.platform == "darwin" else ".so"


# ---- build ------------------------------------------------------------------

def build_wheel(python: Path, src: Path, work: Path, kind: str, baseline: str, lapack_src: Path | None,
                extra_env: dict) -> Path:
    dist = work / f"dist-{kind}"
    if dist.exists():
        shutil.rmtree(dist)
    cmd = [python, "-m", "pip", "wheel", src, "--no-build-isolation", "--no-deps", "--no-index",
           "-w", dist, "-C", f"build-dir={work / f'build-{kind}'}"]
    if baseline_ok(baseline):
        cmd += ["-C", f"cmake.define.BLASIUS_BASELINE_DIR={baseline}"]
    else:
        print("no prebuilt Shipped baseline with both widths: the wheel build builds OpenBLAS")
    if lapack_src:
        cmd += ["-C", f"cmake.define.BLASIUS_LAPACK_SRC={lapack_src}"]
    env = child_env(CMAKE_BUILD_PARALLEL_LEVEL=os.environ.get("BLASIUS_WHEEL_JOBS", "8"), **extra_env)
    run(cmd, env=env, cwd=work)
    wheels = sorted(dist.glob("blasius-*.whl"))
    assert len(wheels) == 1, f"expected one wheel in {dist}, found {wheels}"
    return wheels[0]


def make_venv(base_python: Path, venv: Path) -> Path:
    if venv.exists():
        shutil.rmtree(venv)
    run([base_python, "-m", "venv", venv], env=child_env())
    return venv_python(venv)


def test_build(a) -> None:
    need_tooling()
    work = Path(a.work)
    work.mkdir(parents=True, exist_ok=True)
    wheel = build_wheel(Path(sys.executable), Path(a.src), work, "abi3", a.baseline_dir, a.ref_lapack, {})
    py = make_venv(Path(sys.executable), work / "venv")
    run([py, "-m", "pip", "install", "--no-index", "--no-deps", wheel], env=child_env())
    install_pytest(py, Path(a.src), work)
    state = {"wheel": str(wheel), "python": str(py), "site": str(site_packages(py)), "version": a.version}
    state_path(work, "abi3").write_text(json.dumps(state, indent=1))
    print(json.dumps(state, indent=1))


# ---- contents ---------------------------------------------------------------

def test_contents(a) -> None:
    st = load_state(Path(a.work))
    wheel = Path(st["wheel"])
    version = st["version"]
    sov = soversion_of(version)
    plat = sysconfig.get_platform().replace("-", "_").replace(".", "_")
    expected_name = f"blasius-{pip_version(version)}-cp312-abi3-{plat}.whl"
    if sys.platform.startswith("linux"):
        assert wheel.name == expected_name, f"wheel is {wheel.name}, expected {expected_name}"
    else:
        assert "-cp312-abi3-" in wheel.name, f"wheel {wheel.name} is not cp312-abi3"
    print(f"wheel name: {wheel.name}")

    with zipfile.ZipFile(wheel) as zf:
        infos = zf.infolist()
        names = {i.filename for i in infos}
        links = [i.filename for i in infos if stat.S_ISLNK(i.external_attr >> 16)]
        assert not links, f"the wheel holds symlinks: {links}"

        real = lib_name(sov)
        shim = "libblasius.so" if sys.platform != "darwin" else "libblasius.tbd"
        lib_files = sorted(n.rsplit("/", 1)[1] for n in names
                           if re.fullmatch(r"blasius/lib/libblasius(\.[^/]*)?", n))
        assert lib_files == sorted([real, shim]), (
            f"blasius/lib/libblasius*: {lib_files}, expected exactly [{real}, {shim}]")
        # Exactly one real libblasius in the whole wheel.
        everywhere = [n for n in names if re.search(r"(^|/)libblasius\.(so|\d|dylib)", n)]
        reals = [n for n in everywhere if zf.read(n)[:4] in (b"\x7fELF", b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe")]
        assert reals == [f"blasius/lib/{real}"], f"real libblasius files: {reals}, expected [blasius/lib/{real}]"
        shim_text = zf.read(f"blasius/lib/{shim}").decode()
        if shim == "libblasius.so":
            assert f"INPUT({real})" in shim_text, f"{shim} does not say INPUT({real}): {shim_text!r}"
        for stem in ("libblasius_override",):
            o_real = f"{stem}.so.{sov}" if sys.platform != "darwin" else f"{stem}.{sov}.dylib"
            o_shim = f"{stem}.so" if sys.platform != "darwin" else f"{stem}.tbd"
            for f in (o_real, o_shim):
                assert f"blasius/lib/{f}" in names, f"blasius/lib/{f} is missing"

        # blasius.dropin, and on Linux the drop-in libraries it opens.
        for file in ("dropin.py", "__main__.py", "_run.py"):
            assert f"blasius/{file}" in names, f"blasius/{file} is missing"
        dropin = sorted(n for n in names if n.startswith("blasius/lib/libblasius_scipy"))
        want = [f"blasius/lib/libblasius_scipy_{w}.so.{sov}" for w in ("ilp64", "lp64")]
        assert dropin == (want if sys.platform.startswith("linux") else []), f"drop-in libraries: {dropin}"
        dropin = {n for n in names if n.startswith("blasius/lib/blasius/dropin/")}
        want = {f"blasius/lib/blasius/dropin/lib{part}{family}.so.3"
                for part in ("blas", "cblas", "lapack", "lapacke") for family in ("", "64", "64_")}
        assert dropin == (want if sys.platform.startswith("linux") else set()), f"drop-in libraries: {dropin}"

        for w in ("lp64", "ilp64"):
            f = f"blasius/lib/blasius/libblasius_openblas_{w}{shlib_suffix()}"
            assert f in names, f"Shipped baseline {f} is missing"
            assert zf.read(f)[:4] in (b"\x7fELF", b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe"), (
                f"{f} is not a shared library")

        # Recursive: the C++ definitions of the C API sit in include/blasius/abi/.
        src_inc = Path(a.src) / "include" / "blasius"
        tables = subprocess.run([sys.executable, "-c", "import generate_sources as g; print(*g.outputs(True))"], check=True,
                                capture_output=True, text=True, cwd=Path(a.src) / "tools").stdout.split()
        src_headers = sorted([p.relative_to(src_inc).as_posix() for p in src_inc.rglob("*") if p.is_file()]
                             + [t.removeprefix("include/blasius/") for t in tables if t.startswith("include/blasius/")])
        whl_headers = sorted(n.removeprefix("blasius/include/blasius/") for n in names
                             if n.startswith("blasius/include/blasius/") and not n.endswith("/"))
        assert whl_headers == src_headers, f"headers {whl_headers} != source and generated {src_headers}"

        for f in ("BLASiusConfig.cmake", "BLASiusConfigVersion.cmake", "BLASiusTargets.cmake",
                  "BLASiusWheelRpath.cmake", "BLASiusCheckNames.cmake", "BlasiusAddAdapterPinLibrary.cmake",
                  "BlasiusPinTableHash.cmake", "BlasiusAddFortranModules.cmake"):
            assert f"blasius/lib/cmake/BLASius/{f}" in names, f"CMake package file {f} is missing"
        # The sources blasius_add_adapter_pin_library compiles.
        for f in ("pin_library.cpp", "pin_library_abi.h", "pin_library_build.hpp.in", "lapacke_pinned_slot.hpp",
                  "compiler.hpp", "provider_presets.hpp", "generated/dense_routines.hpp", "generated/dense_signatures.hpp"):
            assert f"blasius/share/blasius/pin_library/{f}" in names, f"pin library source {f} is missing"
        # The modules blasius_add_fortran_modules compiles.
        for f in ("blasius_config.f90", "blasius.f90"):
            assert f"blasius/share/blasius/fortran/{f}" in names, f"Fortran module {f} is missing"

        ext = [n for n in names if re.fullmatch(r"blasius/_blasius\.[^/]+", n) and not n.endswith(".pyi")]
        ext_name = "_blasius.abi3.so"
        assert ext == [f"blasius/{ext_name}"], f"extension module(s) {ext}, expected blasius/{ext_name}"
        for f in ("blasius/__init__.py", "blasius/_layout.py", "blasius/_blasius.pyi", "blasius/py.typed"):
            assert f in names, f"{f} is missing"

        di = f"blasius-{pip_version(version)}.dist-info"
        tags = [ln.split(":", 1)[1].strip() for ln in zf.read(f"{di}/WHEEL").decode().splitlines()
                if ln.startswith("Tag:")]
        assert tags == [f"cp312-abi3-{plat}"] or not sys.platform.startswith("linux"), f"WHEEL tags {tags}"
        eps = zf.read(f"{di}/entry_points.txt").decode()
        assert re.search(r"^\[cmake\.root\]\s*\nblasius\s*=\s*blasius\s*$", eps, re.M) is not None, (
            f"no cmake.root entry point blasius = blasius:\n{eps}")
        # The blasius command: the executable and its console script.
        assert re.search(r"^\[console_scripts\]\s*\nblasius\s*=\s*blasius\._command:main\s*$", eps, re.M) is not None, (
            f"no console script blasius = blasius._command:main:\n{eps}")
        assert "blasius/_command.py" in names, "blasius/_command.py is missing"
        # `blasius[mkl]`, the only extra: where oneMKL is a provider, from the first release with both widths.
        with (Path(a.src) / "presets" / "providers.toml").open("rb") as f:
            (floor,) = [x["version"] for x in tomllib.load(f)["providers"]["mkl"]["floors"]]
        meta = Parser().parsestr(zf.read(f"{di}/METADATA").decode())
        assert meta.get_all("Provides-Extra") == ["mkl"], meta.get_all("Provides-Extra")
        (req,) = [Requirement(r) for r in meta.get_all("Requires-Dist")]
        assert req.name == "mkl" and str(req.specifier) == f">={floor}", f"{req}: the facts say {floor} or newer"
        for system, machine, extra, wanted in (("Linux", "x86_64", "mkl", True), ("Linux", "x86_64", "", False),
                                               ("Linux", "aarch64", "mkl", False), ("Darwin", "x86_64", "mkl", False),
                                               ("Darwin", "arm64", "mkl", False)):
            where = {"platform_system": system, "sys_platform": system.lower(), "platform_machine": machine, "extra": extra}
            assert req.marker.evaluate(where) is wanted, f"{req} on {where}"
        assert (zf.read("blasius/bin/blasius")[:4] in (b"\x7fELF", b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe")
              if "blasius/bin/blasius" in names else False), (
            "blasius/bin/blasius is missing or not an executable")
    print(f"real library: blasius/lib/{real}; shims, baseline, {len(whl_headers)} headers, CMake package, "
          f"{ext_name}; no symlinks")


# ---- import -----------------------------------------------------------------

IMPORT_PROBE = r"""
import ctypes, json, os, sys
import blasius

from object_files import mapped

libdl = ctypes.CDLL(None)
libdl.dlsym.restype = ctypes.c_void_p
libdl.dlsym.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
RTLD_DEFAULT = ctypes.c_void_p(-2) if sys.platform == "darwin" else None
in_global = libdl.dlsym(RTLD_DEFAULT, b"blasius_cblas_dgemm")
control = libdl.dlsym(RTLD_DEFAULT, b"PyLong_FromLong")
maps_after_import = mapped()
# The loaded library itself, without loading anything (RTLD_NOLOAD).
lib = ctypes.CDLL(blasius.get_library(), mode=os.RTLD_NOLOAD | os.RTLD_LOCAL)
lib.blasius_version.restype = ctypes.c_char_p
print(json.dumps({
    "version": blasius.__version__,
    "blasius_version": lib.blasius_version().decode(),
    "global_dgemm": in_global,
    "global_control": control,
    "local_dgemm": ctypes.cast(lib.blasius_cblas_dgemm, ctypes.c_void_p).value,
    "maps": maps_after_import,
    "library": blasius.get_library(),
}))
"""


def test_import(a) -> None:
    st = load_state(Path(a.work))
    p = subprocess.run([st["python"], "-c", object_files.PROBE_PRELUDE + IMPORT_PROBE], env=child_env(), stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE, text=True, cwd=a.work)
    print(p.stderr, file=sys.stderr)
    assert p.returncode == 0, f"the import probe failed:\n{p.stdout}\n{p.stderr}"
    r = json.loads(p.stdout.strip().splitlines()[-1])
    site = Path(st["site"]).resolve()
    sov = soversion_of(st["version"])

    assert r["version"] == r["blasius_version"], (
        f"blasius.__version__ {r['version']!r} != blasius_version() {r['blasius_version']!r}")
    assert r["version"] == st["version"], f"__version__ {r['version']} != project version {st['version']}"
    print(f"__version__ == blasius_version() == {r['version']}")

    libs = [m for m in r["maps"] if "libblasius" in Path(m).name]
    want = str((site / "blasius" / "lib" / lib_name(sov)).resolve())
    assert [str(Path(m).resolve()) for m in libs] == [want], f"libblasius mappings {libs}, expected [{want}]"
    print(f"libblasius mapped once, from {libs[0]}")

    assert r["global_control"], "control: dlsym(RTLD_DEFAULT, PyLong_FromLong) found nothing; the probe is broken"
    assert r["local_dgemm"], "blasius_cblas_dgemm is not in the loaded libblasius"
    if sys.platform == "darwin":
        # dyld hides only the extension that Python opens, not the libraries it needs. That exposes
        # nothing that another library looks up: every name libblasius exports is its own.
        defined = object_files.symbols(want)[0]
        assert defined and all(n.startswith("blasius_") for n in defined), "libblasius exports a name without its prefix"
        print(f"libblasius exports {len(defined)} names, all blasius_")
    else:
        assert not r["global_dgemm"], "dlsym(RTLD_DEFAULT, blasius_cblas_dgemm) found it: libblasius is in global scope"
        print("dlsym(RTLD_DEFAULT, blasius_cblas_dgemm) finds nothing (RTLD_LOCAL); the library has it")

    # macOS maps the libBLAS of Accelerate into any process that uses a system framework.
    providers = [m for m in r["maps"] if not m.startswith("/System/") and (PROVIDER_RE.search(Path(m).name) or "/blasius/lib/blasius/" in m)]
    assert not providers, f"providers mapped after import (load should be lazy): {providers}"
    assert DUPLICATE_WARNING not in p.stderr, f"duplicate-instance Warning at import:\n{p.stderr}"
    print("no provider mapped after import")


# ---- readelf ----------------------------------------------------------------

def test_readelf(a) -> None:
    st = load_state(Path(a.work))
    ext = Path(st["site"]) / "blasius" / "_blasius.abi3.so"
    assert ext.is_file(), f"{ext} is missing"
    lib = lib_name(soversion_of(st["version"]))
    needed = object_files.needed(ext, a.readelf)
    assert lib in needed, f"the extension needs {needed}, without {lib}"
    entries = object_files.search_paths(ext, a.readelf)
    assert entries == [f"{object_files.ORIGIN}/lib"], f"search path {entries}, expected {object_files.ORIGIN}/lib"
    if not object_files.DARWIN:
        assert "(RPATH)" not in run([a.readelf, "-d", ext]), "the search path is an RPATH, not a RUNPATH"
    print(f"needs {lib}; search path {entries[0]}")


# ---- consumers --------------------------------------------------------------

HELPERS = ("import blasius, json; print(json.dumps({k: getattr(blasius, k)() for k in "
           "('get_cmake_dir', 'get_include_dir', 'get_lib_dir', 'get_library')}))")


def helpers(st: dict) -> dict:
    out = run([st["python"], "-c", HELPERS], env=child_env())
    return json.loads(out.strip().splitlines()[-1])


def check_consumer_run(exe: Path, h: dict, st: dict, label: str, readelf: str) -> str:
    sov = soversion_of(st["version"])
    out = run([exe], env=child_env())
    assert f"version {st['version']}" in out, f"{label}: no version line:\n{out}"
    assert "ddot 32" in out, f"{label}: wrong ddot:\n{out}"
    maps = sorted({ln.split(" ", 1)[1].strip() for ln in out.splitlines() if ln.startswith("map ")})
    want_lib = str(Path(h["get_library"]).resolve())
    libs = [m for m in maps if Path(m).name.startswith("libblasius.")]
    assert [str(Path(m).resolve()) for m in libs] == [want_lib], f"{label}: libblasius mapped from {libs}"
    base = [m for m in maps if "libblasius_openblas_lp64" in m]
    want_base = str((Path(h["get_lib_dir"]) / "blasius" / f"libblasius_openblas_lp64{shlib_suffix()}").resolve())
    assert [str(Path(m).resolve()) for m in base] == [want_base], (
        f"{label}: Shipped baseline mapped from {base}, expected {want_base}")
    needed = object_files.needed(exe, readelf)
    assert lib_name(sov) in needed, f"{label}: needs {needed}"
    assert not any("/" in n for n in needed), f"{label}: a path among the needed libraries: {needed}"
    print(f"{label}: runs; needs {lib_name(sov)}; libblasius and the lp64 baseline mapped from the wheel")
    return out


def test_consumers(a) -> None:
    work = Path(a.work)
    st = load_state(work)
    h = helpers(st)
    print(json.dumps(h, indent=1))
    site = Path(st["site"]) / "blasius"
    sov = soversion_of(st["version"])
    assert Path(h["get_cmake_dir"]) == site / "lib" / "cmake" / "BLASius", f"get_cmake_dir {h['get_cmake_dir']}"
    assert (Path(h["get_cmake_dir"]) / "BLASiusConfig.cmake").is_file(), "no BLASiusConfig.cmake in get_cmake_dir()"
    assert (Path(h["get_include_dir"]) / "blasius" / "blasius.h").is_file(), "no blasius/blasius.h in get_include_dir()"
    assert Path(h["get_lib_dir"]).is_dir() and Path(h["get_lib_dir"]) == site / "lib", f"get_lib_dir {h['get_lib_dir']}"
    lib = Path(h["get_library"])
    assert lib.is_absolute() and lib.is_file() and not lib.is_symlink() and lib.name == lib_name(sov), (
        f"get_library {lib} is not the absolute path of the real {lib_name(sov)}")
    print("the four helpers return existing paths")

    src_c = Path(a.src) / "tests" / "python" / "consumer.c"
    out_dir = work / "consumers"
    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir()
    rpath = f"-Wl,-rpath,{h['get_lib_dir']}"

    # get_library() plus an rpath.
    exe1 = out_dir / "by_path"
    run([a.cc, src_c, "-I", h["get_include_dir"], h["get_library"], rpath, "-o", exe1])
    check_consumer_run(exe1, h, st, "get_library() link", a.readelf)

    # -L<get_lib_dir()> -lblasius plus the rpath, through the linker-name shim.
    exe2 = out_dir / "by_name"
    run([a.cc, src_c, "-I", h["get_include_dir"], f"-L{h['get_lib_dir']}", "-lblasius", rpath, "-o", exe2])
    check_consumer_run(exe2, h, st, "-lblasius link", a.readelf)

    # Out-of-tree CMake project with get_cmake_dir() as its prefix path.
    bdir = out_dir / "cmake"
    out = run(["cmake", "-S", Path(a.src) / "tests" / "python" / "consumer_cmake", "-B", bdir, "-G", "Ninja",
               f"-DCMAKE_C_COMPILER={a.cc}", f"-DCMAKE_PREFIX_PATH={h['get_cmake_dir']}"], env=child_env())
    found = re.search(r"BLASIUS_FOUND_AT=\[([^]]*)\]", out)
    assert found and Path(found.group(1)).resolve() == Path(h["get_cmake_dir"]).resolve(), (
        f"find_package(BLASius) did not resolve to get_cmake_dir(): {found and found.group(1)}")
    run(["cmake", "--build", bdir], env=child_env())
    check_consumer_run(bdir / "consumer", h, st, "CMake Consumer (CMAKE_PREFIX_PATH=get_cmake_dir())", a.readelf)

    # The config file location of discovery step (2): <dir of libblasius>/../etc/blasius/blasius.toml,
    # site-packages/blasius/etc/blasius/ in the wheel.
    etc = site / "etc" / "blasius"
    toml = etc / "blasius.toml"
    assert not toml.exists(), f"{toml} exists before the test wrote it (the wheel must not ship one)"
    etc.mkdir(parents=True, exist_ok=True)
    try:
        toml.write_text("threads = 3\n")
        out = run([exe1], env=child_env())
        m = re.search(r"^threads (\S+) source (\d+) origin (.*)$", out, re.M)
        origin = re.sub(r":\d+$", "", m.group(3)) if m else ""
        assert m and m.group(1) == "3" and m.group(2) == "2" and Path(origin).resolve() == toml.resolve(), (
            f"the wheel's etc/blasius/blasius.toml was not read:\n{out}")
        print(f"config discovery step (2) reads {toml}")
    finally:
        shutil.rmtree(site / "etc")


# ---- extension --------------------------------------------------------------

EXT_PROBE = r"""
import json, sys
import blasius
from blasius_consumer_probe import _probe
v = _probe.version()
d = _probe.ddot()
from object_files import mapped
maps = mapped()
print(json.dumps({"blasius": blasius.__version__, "probe": v, "ddot": d, "probe_file": _probe.__file__,
                  "maps": maps}))
"""


def test_extension(a) -> None:
    need_tooling()
    work = Path(a.work)
    st = load_state(work)
    py = Path(st["python"])
    tools = tooling_dir(work)
    ext_src = Path(a.src) / "tests" / "python" / "consumer_ext"
    dist = work / "dist-probe"
    if dist.exists():
        shutil.rmtree(dist)
    bdir = work / "build-probe"
    # blasius is in the venv (the Consumer's build environment); the tooling comes
    # from the repo venv. search.site-packages off: find_package must come
    # through the blasius cmake.root entry point.
    env = child_env(PYTHONPATH=str(tools))
    run([py, "-m", "pip", "wheel", ext_src, "--no-build-isolation", "--no-deps", "--no-index", "-w", dist,
         "-C", f"build-dir={bdir}", "-C", "search.site-packages=false", "-C", "build.verbose=true"],
        env=env, cwd=work)
    cache = (bdir / "CMakeCache.txt").read_text()
    m = re.search(r"^BLASius_DIR:PATH=(.*)$", cache, re.M)
    want_cmake = (Path(st["site"]) / "blasius" / "lib" / "cmake" / "BLASius").resolve()
    assert m and Path(m.group(1)).resolve() == want_cmake, (
        f"the Consumer found BLASius at {m and m.group(1)}, expected {want_cmake} (cmake.root)")
    print(f"find_package(BLASius) through the cmake.root entry point: {m.group(1)}")
    wheels = sorted(dist.glob("blasius_consumer_probe-*.whl"))
    assert len(wheels) == 1, f"expected one probe wheel, found {wheels}"
    run([py, "-m", "pip", "install", "--no-index", "--no-deps", "--force-reinstall", wheels[0]], env=child_env())

    probe_so = next((Path(st["site"]) / "blasius_consumer_probe").glob("_probe*.so"))
    sov = soversion_of(st["version"])
    needed = object_files.needed(probe_so, a.readelf)
    assert lib_name(sov) in needed, f"the probe needs {needed}, without {lib_name(sov)}"
    rp = object_files.search_paths(probe_so, a.readelf)
    assert rp == [f"{object_files.ORIGIN}/../blasius/lib"], f"probe rpath {rp}, expected {object_files.ORIGIN}/../blasius/lib"
    print(f"probe: needs {lib_name(sov)}, rpath {rp[0]} (blasius_wheel_rpath)")

    p = subprocess.run([py, "-c", object_files.PROBE_PRELUDE + EXT_PROBE], env=child_env(), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, cwd=work)
    print(p.stderr, file=sys.stderr)
    assert p.returncode == 0, f"importing the Consumer extension failed:\n{p.stdout}\n{p.stderr}"
    r = json.loads(p.stdout.strip().splitlines()[-1])
    assert r["probe"] == r["blasius"], f"probe sees version {r['probe']}, blasius {r['blasius']}"
    assert r["ddot"] == 32.0, f"probe ddot {r['ddot']}"
    libs = sorted({str(Path(m).resolve()) for m in r["maps"] if Path(m).name.startswith("libblasius.")})
    assert libs == [str((Path(st["site"]) / "blasius" / "lib" / lib_name(sov)).resolve())], (
        f"libblasius mappings with the Consumer extension: {libs}")
    assert DUPLICATE_WARNING not in p.stderr, f"duplicate-instance Warning:\n{p.stderr}"
    print(f"Consumer extension shares the one libblasius ({libs[0]}); no duplicate-instance Warning")


# ---- rpath ------------------------------------------------------------------

RPATH_CASES = [
    (".", "/blasius/lib"),
    ("mypkg", "/../blasius/lib"),
    ("mypkg/_core", "/../../blasius/lib"),
    ("mypkg/sub/../_core", "/../../blasius/lib"),
    ("blasius", "/../blasius/lib"),
]
ESCAPES = ["..", "mypkg/../..", "mypkg/../../other", "../site-packages/mypkg", "/abs/mypkg"]


def test_rpath(a) -> None:
    work = Path(a.work)
    cmake_dir = helpers(load_state(work))["get_cmake_dir"]
    origin = "@loader_path" if sys.platform == "darwin" else "$ORIGIN"
    src = Path(a.src) / "tests" / "python" / "wheel_rpath"
    root = work / "rpath"
    if root.exists():
        shutil.rmtree(root)
    for i, (d, tail) in enumerate(RPATH_CASES):
        out = run(["cmake", "-S", src, "-B", root / f"ok{i}", f"-DBLASius_DIR={cmake_dir}",
                   f"-DCMAKE_C_COMPILER={a.cc}", f"-DPROBE_INSTALL_DIR={d}"], env=child_env())
        m = re.search(r"BLASIUS_WHEEL_RPATH=\[([^]]*)\]", out)
        assert m and m.group(1) == origin + tail, (
            f"INSTALL_DIR {d!r}: rpath {m and m.group(1)!r}, want {origin + tail!r}")
        print(f"INSTALL_DIR {d!r}: {m.group(1)}")
    for i, d in enumerate(ESCAPES):
        out = run(["cmake", "-S", src, "-B", root / f"bad{i}", f"-DBLASius_DIR={cmake_dir}",
                   f"-DCMAKE_C_COMPILER={a.cc}", f"-DPROBE_INSTALL_DIR={d}"], env=child_env(), expect_fail=True)
        assert re.search(r"climbs\s+out\s+of\s+site-packages|is\s+absolute", out) is not None, (
            f"INSTALL_DIR {d!r} failed configure for another reason:\n{out}")
        print(f"INSTALL_DIR {d!r}: configure fails")
    shutil.rmtree(root)


# ---- pin-library ------------------------------------------------------------

def test_pin_library(a) -> None:
    """blasius_add_adapter_pin_library from the wheel (tests/pin_library)."""
    work = Path(a.work)
    cmake_dir = helpers(load_state(work))["get_cmake_dir"]
    root = work / "pin_library"
    if root.exists():
        shutil.rmtree(root)
    build = root / "build"
    run(["cmake", "-S", Path(a.src) / "tests" / "pin_library" / "consumer", "-B", build, "-G", "Ninja",
         f"-DBLASius_DIR={cmake_dir}", f"-DCMAKE_C_COMPILER={a.cc}", f"-DCMAKE_CXX_COMPILER={a.cxx}",
         f"-DPIN_FIXTURE_SRC={Path(a.src) / 'src' / 'mgr' / 'test_fortran_provider.c'}"], env=child_env())
    run(["cmake", "--build", build], env=child_env())
    (root / "work").mkdir()
    # CMake names a MODULE library .so on macOS too.
    out = run([build / "pin_runner", "shared", build / "libpin_fixture.so", root / "work", build / "libpins.so"],
              env=child_env(BLASIUS_LOG="error"))
    assert "pin_runner shared: ok" in out, f"the pin runner did not report ok:\n{out}"
    print(out.strip())
    shutil.rmtree(root)


# ---- info and bench ---------------------------------------------------------

def command_script(st: dict) -> Path:
    """The installed `blasius` console script."""
    script = Path(st["python"]).parent / "blasius"
    assert script.is_file(), f"{script} is missing: no blasius console script"
    return script


def test_info(a) -> None:
    """`blasius info` from the installed console script reports the wheel's own
    libblasius and Shipped baseline, and the same settings as blasius.explain()."""
    st = load_state(Path(a.work))
    env = child_env(BLASIUS_DENSE_ILP64_PROVIDER="/nonexistent/libnone.so")
    out = run([command_script(st), "info"], env=env)
    print(out)
    assert re.search(rf"^  library:     {re.escape(st['site'])}/\S*libblasius\S*$", out, re.M) is not None, (
        "the library is not the wheel's")
    sections = dict(re.findall(r"^((?:dense|sparse)\.i?lp64)\n((?:  .*\n)+)", out, re.M))
    assert set(sections) == {"dense.lp64", "dense.ilp64", "sparse.lp64", "sparse.ilp64"}
    # The Slot whose configured provider is missing falls back like the other.
    for w in ("lp64", "ilp64"):
        active = re.search(r"^  Active provider: \S+  (\S+)$", sections[f"dense.{w}"], re.M)
        assert active is not None and active.group(1).startswith(st["site"]), f"dense.{w} is not on the Shipped baseline"
        assert "Active provider: reference  (built in)" in sections[f"sparse.{w}"]
    explained = json.loads(run([st["python"], "-c", "import blasius, json; print(json.dumps("
                                "{k: v.value for k, v in blasius.explain().items()}))"], env=env))
    for key, value in explained.items():
        if not key.startswith("sparse.") or not key.endswith(".auto_order"):
            assert f"    {key} = {value or '(empty)'}  [" in out, f"info and blasius.explain() differ on {key} = {value!r}"
    assert "/nonexistent/libnone.so' (env BLASIUS_DENSE_ILP64_PROVIDER) could not be used" in out



def pip_mkl(python: Path, prefix: Path, library: str) -> Path:
    """Have pip install `library` as the oneMKL wheel installs libmkl_rt.so.3, in <prefix>/lib,
    and return the site-packages for PYTHONPATH."""
    wheel = prefix.parent / "mkl-2026.1.0-py3-none-any.whl"
    files = {"mkl-2026.1.0.data/data/lib/libmkl_rt.so.3": Path(library).read_bytes(),
             "mkl-2026.1.0.dist-info/METADATA": b"Metadata-Version: 2.1\nName: mkl\nVersion: 2026.1.0\n",
             "mkl-2026.1.0.dist-info/WHEEL": b"Wheel-Version: 1.0\nRoot-Is-Purelib: true\nTag: py3-none-any\n"}
    files["mkl-2026.1.0.dist-info/RECORD"] = "".join(f"{n},,\n" for n in (*files, "mkl-2026.1.0.dist-info/RECORD")).encode()
    with zipfile.ZipFile(wheel, "w") as zf:
        for name, data in files.items():
            zf.writestr(name, data)
    run([python, "-m", "pip", "install", "--no-index", "--no-deps", "--ignore-installed", "--prefix", prefix, wheel], env=child_env())
    assert (prefix / "lib" / "libmkl_rt.so.3").is_file()
    (site,) = prefix.glob("lib/python*/site-packages")
    return site


def test_info_mkl(a) -> None:
    """`blasius info` finds the oneMKL that pip installed, as `import blasius` does: it is
    listed, and it is the Active provider only when `mkl` is named."""
    st = load_state(Path(a.work))
    top = fresh_dir(Path(a.work) / "info-mkl")
    site = pip_mkl(Path(st["python"]), top / "prefix", dict(f.split("=", 1) for f in a.fixture)["plain"])
    library = re.escape(str(top / "prefix" / "lib" / "libmkl_rt.so.3"))
    env = child_env(BLASIUS_CONFIG="", PYTHONPATH=str(site))
    env.pop("MKLROOT", None)
    for named in (False, True):
        out = run([command_script(st), "info"], env=env | ({"BLASIUS_DENSE_ALL_PROVIDER": "mkl"} if named else {}))
        print(out)
        assert len(re.findall(rf"^    mkl +{library}$", out, re.M)) == 2, "mkl is not listed for both widths"
        active = re.findall(rf"^  Active provider: libmkl_rt\.so\.3  {library}$", out, re.M)
        assert len(active) == (2 if named else 0), f"named: {named}, active: {active}"


def test_bench(a) -> None:
    """`blasius bench` from the installed console script runs the packaged executable
    against the wheel's own Shipped baseline and prints the config lines."""
    st = load_state(Path(a.work))
    other = "netlib" if sys.platform.startswith("linux") else "scipy-openblas"  # a word of this platform, so that few run
    out = run([command_script(st), "bench", "--routines", "dgemm,dgetrf", "--sizes", "8", "--budget", "2", "--providers", other],
              env=child_env())
    print(out)
    baseline = re.search(r"^\s*base\s+shipped-baseline\s.*?(\S*libblasius_openblas_lp64\S*)", out, re.M)
    assert baseline is not None, "no Shipped baseline row for dense.lp64"
    assert baseline.group(1).startswith(st["site"]), f"the Shipped baseline {baseline.group(1)} is not the wheel's"
    for needle in ("dense.ilp64", "Config lines (blasius.toml):", 'dense.lp64.provider = "auto"'):
        assert needle in out, f"blasius bench output lacks {needle!r}"


# ---- free-threaded ----------------------------------------------------------

FT_PROBE = r"""
import json, sys, warnings
warnings.simplefilter("error")
import blasius
print(json.dumps({"gil": sys._is_gil_enabled(), "version": blasius.__version__,
                  "ext": blasius._blasius.__file__}))
"""


def test_free_threaded(a) -> None:
    need_tooling()
    ft = a.ft_python
    if not ft or not Path(ft).exists():
        skip("no free-threaded CPython found (e.g. `uv python install 3.14t`, then "
             "-DBLASIUS_PYTHON_FT=<its python>)")
    info = run([ft, "-c", "import sys, sysconfig; print(sysconfig.get_config_var('Py_GIL_DISABLED'), "
                "sys.version_info[0], sys.version_info[1])"], env=child_env()).split()
    assert info[0] == "1", f"{ft} is not a free-threaded build"
    tag = f"cp{info[1]}{info[2]}"
    work = Path(a.work)
    work.mkdir(parents=True, exist_ok=True)
    py = make_venv(Path(ft), work / "venv-ft")
    tools = tooling_dir(work / "ft")
    wheel = build_wheel(py, Path(a.src), work, "ft", a.baseline_dir, a.ref_lapack,
                        {"PYTHONPATH": str(tools)})
    plat = sysconfig.get_platform().replace("-", "_").replace(".", "_")
    want = f"blasius-{pip_version(a.version)}-{tag}-{tag}t-{plat}.whl"
    assert wheel.name == want or not sys.platform.startswith("linux"), (
        f"free-threaded wheel {wheel.name}, expected {want}")
    print(f"free-threaded wheel: {wheel.name}")
    run([py, "-m", "pip", "install", "--no-index", "--no-deps", "--force-reinstall", wheel], env=child_env())
    install_pytest(py, Path(a.src), work)
    out = run([py, "-c", FT_PROBE], env=child_env())
    r = json.loads(out.strip().splitlines()[-1])
    assert r["gil"] is False, f"the GIL is enabled after import blasius: {r}"
    assert r["version"] == a.version, f"__version__ {r['version']}"
    print(f"import blasius under {tag}t: sys._is_gil_enabled() is False ({Path(r['ext']).name})")
    state = {"wheel": str(wheel), "python": str(py), "site": str(site_packages(py)), "version": a.version}
    state_path(work, "ft").write_text(json.dumps(state, indent=1))


# ---- stub and doctest --------------------------------------

def stub_check(a, stub: Path) -> subprocess.CompletedProcess:
    st = load_state(Path(a.work))
    cmd = [sys.executable, Path(a.src) / "tools" / "gen_python_stub.py", "--python", st["python"],
           "--check", "--stub", stub]
    print("+ " + " ".join(str(c) for c in cmd), flush=True)
    p = subprocess.run([str(c) for c in cmd], env=child_env(), stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True)
    print(p.stdout)
    return p


def test_stub(a) -> None:
    need_tooling()
    stub = Path(a.src) / "python" / "blasius" / "_blasius.pyi"
    assert stub_check(a, stub).returncode == 0, f"{stub} is stale: regenerate it (the command above)"


def test_stub_planted(a) -> None:
    """A copy of the committed stub with one docstring changed must fail the check."""
    need_tooling()
    stub = Path(a.src) / "python" / "blasius" / "_blasius.pyi"
    planted = Path(a.work) / "stub-planted" / "_blasius.pyi"
    planted.parent.mkdir(parents=True, exist_ok=True)
    text = stub.read_text()
    edited = text.replace('"""What a BLASius call reports."""', '"""A hand edit the check must catch."""', 1)
    assert edited != text, "the planted edit did not apply: the status docstring moved"
    planted.write_text(edited)
    p = stub_check(a, planted)
    assert p.returncode == 1 and "differs from stubgen output" in p.stdout, "the stub check accepted a hand-edited stub"
    print("the stub check rejects a hand-edited stub")


def doctest_run(a, *markdown: Path) -> subprocess.CompletedProcess:
    st = load_state(Path(a.work))
    case_dir = Path(a.work) / "doctest"
    case_dir.mkdir(parents=True, exist_ok=True)
    cmd = [st["python"], *INNER_PYTEST, HERE / "doctest_check.py", "--src", a.src]
    for m in markdown:
        cmd += ["--markdown", m]
    print("+ " + " ".join(str(c) for c in cmd), flush=True)
    p = subprocess.run([str(c) for c in cmd], env=child_env(BLASIUS_CONFIG=""), cwd=case_dir,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(p.stdout)
    return p


def test_doctest(a) -> None:
    assert doctest_run(a).returncode == 0, "a documentation example failed (above)"


PLANTED_BROKEN = """# Planted page

```pycon
>>> import blasius
>>> blasius.status.ok.name
'not ok'
```
"""

PLANTED_SKIP = """# Planted page

```pycon
>>> import blasius
>>> blasius.get_num_threads()  # doctest: +SKIP
4
```
"""


def test_doctest_planted(a) -> None:
    """A wrong expected output, and a +SKIP with no reason, must each fail the check."""
    d = Path(a.work) / "doctest-planted"
    d.mkdir(parents=True, exist_ok=True)
    for name, text, expect in (("broken.md", PLANTED_BROKEN, "1 failed"),
                               ("skip.md", PLANTED_SKIP, "needs a `>>> # skip: <reason>`")):
        page = d / name
        page.write_text(text)
        p = doctest_run(a, page)
        assert p.returncode == 1 and expect in p.stdout, f"the doctest check accepted {page}"
        print(f"the doctest check rejects {name}")


# ---- bindings ---------------------------------------------------------------

@pytest.mark.parametrize("case", cases("bindings_check.py"))
def test_bindings(a, case) -> None:
    """One test of bindings_check.py, in the venv of the abi3 wheel (or, with
    --kind ft, of the free-threaded one), with a clean BLASius environment and
    no config file; some cases add their own environment."""
    work = Path(a.work)
    if a.kind == "ft" and not state_path(work, "ft").exists():
        skip("no free-threaded wheel: python.free_threaded did not build one (no free-threaded CPython)")
    st = load_state(work, a.kind)
    fx = dict(f.split("=", 1) for f in a.fixture)
    case_dir = work / "bindings" / f"{a.kind}-{case}"
    if case_dir.exists():
        shutil.rmtree(case_dir)
    case_dir.mkdir(parents=True)
    extra = {"BLASIUS_CONFIG": ""}
    dense_a = {"BLASIUS_DENSE_LP64_PROVIDER": f"{fx.get('swap_a', '')},prefix=fx_",
               "BLASIUS_DENSE_ILP64_PROVIDER": f"{fx.get('swap_a', '')},prefix=fx_,suffix=64_"}
    if case in ("config_text", "config_file"):
        extra.update(BLASIUS_THREADS="4")
    elif case in ("eager", "eager_load_all"):
        extra.update(BLASIUS_LOAD="eager", **dense_a)
    elif case == "lazy":
        extra.update(dense_a)
    elif case == "bypass":
        extra["DYLD_INSERT_LIBRARIES" if sys.platform == "darwin" else "LD_PRELOAD"] = fx["bypass_object"]
    elif case == "scipy_openblas":
        if not _has("scipy-openblas32"):
            skip(f"scipy-openblas32 is not installed in the tooling venv ({sys.prefix}); "
                 "`pip install scipy-openblas32 scipy-openblas64` there to run this check")
        dists = [n for n in ("scipy-openblas32", "scipy-openblas64") if _has(n)]
        extra.update(BLASIUS_DENSE_PROVIDER="scipy-openblas",
                     PYTHONPATH=str(linked_dists(case_dir / "site", dists)))
    elif case.startswith("mkl_"):
        extra.update(PYTHONPATH=str(pip_mkl(Path(st["python"]), case_dir / "prefix", fx["plain"])), MKLROOT="")
        if case != "mkl_not_named":
            extra.update(BLASIUS_DENSE_ALL_PROVIDER="mkl")
        if case == "mkl_root_first":
            extra.update(MKLROOT=str(case_dir / "mklroot"))
            (case_dir / "mklroot" / "lib").mkdir(parents=True)
            shutil.copy(fx["plain"], case_dir / "mklroot" / "lib" / "libmkl_rt.so.3")
    cmd = [st["python"], *INNER_PYTEST, f"{HERE / 'bindings_check.py'}::test_{case}",
           *[f"--fixture={f}" for f in a.fixture]]
    run_inner(cmd, child_env(**extra), case_dir, f"bindings case {case} ({a.kind})")


# ---- threadpoolctl ----------------------------------------------------------

def tpc_dir(work: Path, version: str) -> Path:
    return work / "threadpoolctl" / version


def test_threadpoolctl_install(a) -> None:
    """Install threadpoolctl==<--tpc> into its own directory (pip --target), so the versions
    never meet in one environment and the tooling venv is left alone. Skipped when pip cannot
    fetch it (offline); the cases then skip too."""
    target = tpc_dir(Path(a.work), a.tpc)
    if (target / "threadpoolctl.py").exists():
        return
    target.parent.mkdir(parents=True, exist_ok=True)
    cmd = [sys.executable, "-m", "pip", "install", "--quiet", "--no-deps", "--disable-pip-version-check",
           "--target", str(target), f"threadpoolctl=={a.tpc}"]
    print("+ " + " ".join(cmd), flush=True)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(p.stdout)
    if p.returncode != 0:
        shutil.rmtree(target, ignore_errors=True)
        skip(f"cannot install threadpoolctl=={a.tpc} (offline?)")


@pytest.mark.parametrize("case", cases("threadpoolctl_check.py"))
def test_threadpoolctl(a, case) -> None:
    """One test of threadpoolctl_check.py, in the venv of the abi3 wheel (or --kind ft), with the
    threadpoolctl of --tpc on PYTHONPATH (none for --tpc none)."""
    work = Path(a.work)
    if a.kind == "ft" and not state_path(work, "ft").exists():
        skip("no free-threaded wheel: python.free_threaded did not build one (no free-threaded CPython)")
    st = load_state(work, a.kind)
    extra = {"BLASIUS_CONFIG": ""}
    if a.tpc != "none":
        target = tpc_dir(work, a.tpc)
        if not (target / "threadpoolctl.py").exists():
            skip(f"threadpoolctl=={a.tpc} is not installed under {target} (offline?)")
        extra["PYTHONPATH"] = str(target)
    case_dir = work / "threadpoolctl" / f"{a.kind}-{a.tpc}-{case}"
    if case_dir.exists():
        shutil.rmtree(case_dir)
    case_dir.mkdir(parents=True)
    cmd = [st["python"], *INNER_PYTEST, f"{HERE / 'threadpoolctl_check.py'}::test_{case}",
           *[f"--fixture={f}" for f in a.fixture]]
    run_inner(cmd, child_env(**extra), case_dir, f"threadpoolctl case {case} (threadpoolctl {a.tpc}, {a.kind})")


# ---- blasius.dropin ---------------------------------------------------------

def dropin_packages(work: Path) -> Path:
    return work / "dropin" / "packages"


def test_dropin_install(a) -> None:
    """The NumPy and SciPy wheels of dropin_requirements.txt into a directory of their own
    (pip --target). Skipped when pip cannot fetch them (offline); the cases then skip too."""
    if not sys.platform.startswith("linux"):
        skip("blasius.dropin is for Linux")
    if a.lgpl_deps == "refuse":
        skip("BLASIUS_LGPL_DEPS is refuse, and NumPy's x86_64 wheel bundles libquadmath")
    pins = HERE / "dropin_requirements.txt"
    target = dropin_packages(Path(a.work))
    if (target / pins.name).exists() and (target / pins.name).read_text() == pins.read_text():
        return
    shutil.rmtree(target, ignore_errors=True)
    target.parent.mkdir(parents=True, exist_ok=True)
    cmd = [sys.executable, "-m", "pip", "install", "--quiet", "--no-deps", "--only-binary", ":all:",
           "--disable-pip-version-check", "--target", str(target), "-r", str(pins)]
    print("+ " + " ".join(cmd), flush=True)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(p.stdout)
    if p.returncode != 0:
        shutil.rmtree(target, ignore_errors=True)
        skip("cannot install the packages of dropin_requirements.txt (offline?)")
    shutil.copy(pins, target)


def dropin_env(work: Path, *path: Path, **extra: str) -> dict:
    target = dropin_packages(work)
    if not (target / "numpy").exists():
        skip(f"no NumPy and SciPy under {target} (python.dropin_install skipped)")
    return child_env(BLASIUS_CONFIG="", PYTHONPATH=os.pathsep.join(map(str, (target, *path))), **extra)


def fresh_dir(d: Path) -> Path:
    if d.exists():
        shutil.rmtree(d)
    d.mkdir(parents=True)
    return d


def dropin_case(a, script: str, case: str) -> None:
    """One test of `script`, in the venv of the abi3 wheel."""
    work = Path(a.work)
    env = dropin_env(work)
    case_dir = fresh_dir(work / "dropin" / f"{Path(script).stem}-{case}")
    cmd = [load_state(work)["python"], *INNER_PYTEST, f"{HERE / script}::test_{case}",
           f"--basetemp={case_dir / 'tmp'}", *[f"--fixture={f}" for f in a.fixture]]
    run_inner(cmd, env, case_dir, f"{script} case {case}")


@pytest.mark.parametrize("case", cases("dropin_check.py"))
def test_dropin(a, case) -> None:
    dropin_case(a, "dropin_check.py", case)


@pytest.mark.parametrize("case", cases("run_check.py"))
def test_run(a, case) -> None:
    dropin_case(a, "run_check.py", case)


# The suites that ship in the wheels, and the threads each library gets while they run. SciPy skips
# its tests of very large matrices by the memory that is free at that moment: a fixed figure, below
# what any of them asks for, makes every run skip the same ones.
SUITES = ("numpy.linalg", "scipy.linalg", "scipy.sparse.linalg")
SUITE_THREADS = "2"
SUITE_MEMORY = "6G"


def run_suites(a, name: str, served_by: dict[str, Path] | None = None, **settings: str) -> dict[str, str]:
    """The outcome of every test of SUITES: on the wheels alone, or through BLASius with the
    environment variables `settings` and, for each width, the provider file that must serve it."""
    work = Path(a.work)
    case_dir = fresh_dir(work / "dropin" / f"suite-{name}")
    report = case_dir / "providers.json"
    env = dropin_env(work, HERE, SCIPY_AVAILABLE_MEM=SUITE_MEMORY,
                     **{f"{v}_NUM_THREADS": SUITE_THREADS for v in ("OPENBLAS", "MKL", "OMP")})
    plugin = []
    if served_by:
        env.update(BLASIUS_THREADS=SUITE_THREADS, BLASIUS_DROPIN_REPORT=str(report), **settings)
        plugin = ["-p", "dropin_suite"]
    # An empty configuration file keeps this repository's pytest settings out.
    (case_dir / "pytest.ini").write_text("[pytest]\n")
    cmd = [load_state(work)["python"], "-B", "-m", "pytest", "-q", "-c", case_dir / "pytest.ini",
           "-p", "no:cacheprovider", *plugin, f"--junitxml={case_dir / 'results.xml'}", "--pyargs", *SUITES]
    print("+ " + " ".join(str(c) for c in cmd), flush=True)
    with (case_dir / "log.txt").open("w") as log:
        p = subprocess.run([str(c) for c in cmd], env=env, cwd=case_dir, stdout=log, stderr=subprocess.STDOUT)
    tail = (case_dir / "log.txt").read_text(errors="replace").splitlines()[-15:]
    print(f"{name}: {tail[-1] if tail else 'no output'}", flush=True)
    assert p.returncode in (0, 1), f"pytest ended with {p.returncode}:\n" + "\n".join(tail)
    outcomes = {}
    for case in ElementTree.parse(case_dir / "results.xml").iter("testcase"):
        kinds = {child.tag for child in case} & {"failure", "error", "skipped"}
        outcomes[f"{case.get('classname')}::{case.get('name')}"] = min(kinds, default="passed")
    if served_by:
        for width, path in json.loads(report.read_text()).items():
            assert path and Path(path).samefile(served_by[width]), (
                f"{width} was served by {path or 'nothing'}, not {served_by[width]}")
    return outcomes


def test_dropin_suite_direct(a) -> None:
    """The suites on the wheels alone: what the other runs are compared with."""
    outcomes = run_suites(a, "direct")
    (Path(a.work) / "dropin" / "direct.json").write_text(json.dumps(outcomes))
    assert sum(o == "passed" for o in outcomes.values()) > 10000


@pytest.mark.parametrize("name", ["baseline", "bundled", "mkl"])
def test_dropin_suite(a, name) -> None:
    """The same suites through BLASius: as many passes, and no test that fails only here."""
    work = Path(a.work)
    dropin_env(work)  # skips without the packages
    direct = json.loads((work / "dropin" / "direct.json").read_text())
    if name == "baseline":
        # What an unconfigured BLASius serves.
        lib = Path(load_state(work)["site"]) / "blasius" / "lib" / "blasius"
        served_by = {w: lib / f"libblasius_openblas_{w}.so" for w in ("lp64", "ilp64")}
        settings = {}
    elif name == "bundled":
        (ilp64,) = (dropin_packages(work) / "numpy.libs").glob("libscipy_openblas64_*.so")
        (lp64,) = (dropin_packages(work) / "scipy.libs").glob("libscipy_openblas*.so")
        served_by = {"lp64": lp64, "ilp64": ilp64}
        settings = {"BLASIUS_DENSE_LP64_PROVIDER": f"{lp64},prefix=scipy_",
                    "BLASIUS_DENSE_ILP64_PROVIDER": f"{ilp64},prefix=scipy_,suffix=64_"}
    else:
        mkl = Path(dict(f.split("=", 1) for f in a.fixture).get("mkl", ""))
        if not mkl.is_file():
            skip("no libmkl_rt (configure -DBLASIUS_TEST_MKL_RT=<libmkl_rt.so.3>)")
        served_by = {"lp64": mkl, "ilp64": mkl}
        settings = {"BLASIUS_DENSE_ALL_PROVIDER": "mkl", "MKLROOT": str(mkl.parents[1])}
    outcomes = run_suites(a, name, served_by, **settings)
    count = {k: sum(o == "passed" for o in d.values()) for k, d in (("direct", direct), (name, outcomes))}
    worse = {t: o for t, o in outcomes.items() if o in ("failure", "error") and direct.get(t) == "passed"}
    print(f"passed: {count}")
    assert not worse, f"{len(worse)} tests fail only through BLASius: {sorted(worse)[:10]}"
    assert count[name] == count["direct"], f"pass counts differ: {count}"


def _has(name: str) -> bool:
    try:
        importlib.metadata.distribution(name)
        return True
    except importlib.metadata.PackageNotFoundError:
        return False
