# SPDX-License-Identifier: Apache-2.0
"""The Fortran modules in a project of their own (tests/fortran_modules/CMakeLists.txt), for one
compiler and one way to get BLASius: installed, where pkg-config is tried too, or subdirectory.

The providers are the Shipped baseline and a copy of it under another path, so a Swap needs nothing
that a machine may lack.
"""

import os
import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

SKIP_TAG = "BLASIUS_SKIP"
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
DARWIN = sys.platform == "darwin"
SUFFIX = ".dylib" if DARWIN else ".so"
WIDTHS = {"blas": "lp64", "blas64": "ilp64"}
ENV = {k: v for k, v in os.environ.items() if not k.startswith("BLASIUS_")} | {
    "BLASIUS_CONFIG": "", "OPENBLAS_NUM_THREADS": "1", "OMP_NUM_THREADS": "1"}


def pytest_generate_tests(metafunc):
    if "lib" in metafunc.fixturenames:
        metafunc.parametrize("lib", WIDTHS)


def run(cmd, **kw) -> subprocess.CompletedProcess:
    p = subprocess.run([str(c) for c in cmd], text=True, errors="replace", capture_output=True, **{"env": ENV, **kw})
    assert p.returncode == 0, f"{' '.join(str(c) for c in cmd)}\n{p.stdout}{p.stderr}"
    return p


@pytest.fixture(scope="module")
def o(request) -> dict:
    """The command line's options, or a skip when the compiler is not here."""
    opts = {k: request.config.getoption("--" + k.replace("_", "-"))
            for k in ("fc", "route", "main_build", "baseline", "work", "configure", "names")}
    if shutil.which(opts["fc"]) is None:
        pytest.skip(f"{SKIP_TAG}: no {opts['fc']}")
    shutil.rmtree(opts["work"], ignore_errors=True)
    opts["work"].mkdir(parents=True)
    return opts


@pytest.fixture(scope="module")
def example(o) -> Path:
    """The example at the head of the documentation's section, as a user copies it."""
    section = (ROOT / "docs" / "API_FORTRAN.md").read_text().split("\n## The Fortran modules\n")[1]
    path = o["work"] / "example.f90"
    path.write_text(re.search(r"^```fortran\n(.*?)^```$", section, re.M | re.S)[1])
    return path


@pytest.fixture(scope="module")
def prefix(o) -> Path:
    path = o["work"] / "prefix"
    run(["cmake", "--install", o["main_build"], "--prefix", path])
    return path


@pytest.fixture(scope="module")
def build(o, example, request) -> Path:
    """The project, built."""
    tree = o["work"] / "build"
    args = ["cmake", "-S", HERE, "-B", tree, "-G", "Ninja", f"-DCMAKE_Fortran_COMPILER={o['fc']}", f"-DEXAMPLE={example}",
            f"-DBLASIUS_FROM={o['route']}", "-DCMAKE_BUILD_TYPE=Release"]
    if o["route"] == "installed":
        args.append(f"-DCMAKE_PREFIX_PATH={request.getfixturevalue('prefix')}")
    else:
        args += [f"-DBLASIUS_SRC={ROOT}", *o["configure"]]
    run(args)
    run(["cmake", "--build", tree, "--parallel", "2"])
    return tree


@pytest.fixture(scope="module")
def providers(o) -> dict[str, tuple[str, str, Path]]:
    """Per width: two Provider specs, and the second one's library."""
    out = {}
    for width in WIDTHS.values():
        library = o["work"] / f"second-{width}{SUFFIX}"
        shutil.copy2(o["baseline"] / f"libblasius_openblas_{width}{SUFFIX}", library)
        out[width] = ("shipped-baseline", f"{library},prefix=blasius_{width}_", library)
    return out


def test_the_documented_example_runs(build, lib):
    p = run([build / f"example_{lib}"])
    assert "error" not in p.stderr, p.stderr


def test_whole_arrays_and_a_swap(build, providers, lib):
    assert run([build / f"whole_arrays_{lib}", *providers[WIDTHS[lib]]]).stdout.splitlines()[-1] == "ok"


def test_sections_are_passed_in_place(build, lib):
    assert run([build / f"in_place_{lib}"]).stdout == "ok\n"


def test_a_failure_without_stat_ends_the_program(build, lib):
    program = build / f"refuses_{lib}"
    assert "still running" in run([program, "fine"]).stdout
    for case, message in (("provider", "blasius_set_provider: unknown_key"), ("shapes", "gemm: the shapes do not fit together"),
                          ("singular", "gesv: info = 1")):
        p = subprocess.run([program, case], env=ENV, text=True, capture_output=True)
        assert p.returncode != 0 and message in p.stderr and "still running" not in p.stdout, (case, p.stdout, p.stderr)


@pytest.mark.parametrize("module", ["blasius_lp64", "blasius_ilp64"])
def test_the_usual_names(o, build, lib, module):
    program = build / f"{module}_{lib}"
    if o["names"] == "OFF":
        assert not program.exists()
        return
    assert run([program, "shipped-baseline"]).stdout == "ok\n"


def test_libblasius_needs_no_fortran_runtime(o, build):
    library = next((o["work"] / "prefix" / "lib" if o["route"] == "installed" else build / "blasius").glob(
        "libblasius.*.*.*.dylib" if DARWIN else "libblasius.so.*.*.*"))
    needed = run(["otool", "-L", library] if DARWIN else ["readelf", "-d", library]).stdout
    asks = "compatibility version" if DARWIN else "NEEDED"
    lines = [line for line in needed.splitlines() if asks in line]
    assert lines, needed
    assert not re.search(r"gfortran|flang|FortranRuntime|quadmath", "\n".join(line.rsplit("/", 1)[-1] for line in lines)), needed


def test_pkg_config(o, example, lib, request):
    if o["route"] != "installed":
        return
    if shutil.which("pkg-config") is None:
        pytest.skip(f"{SKIP_TAG}: no pkg-config")
    prefix = request.getfixturevalue("prefix")
    env = {**ENV, "PKG_CONFIG_PATH": str(prefix / "lib" / "pkgconfig")}
    modules = Path(run(["pkg-config", "--variable=fortrandir", "blasius"], env=env).stdout.strip())
    flags = shlex.split(run(["pkg-config", "--libs", "blasius"], env=env).stdout)
    work = o["work"] / f"pkg-config-{lib}"
    work.mkdir()
    wide = ["-fdefault-integer-8"] if lib == "blas64" else []
    run([o["fc"], *wide, modules / "blasius_config.f90", modules / "blasius.f90", example, *flags,
         f"-Wl,-rpath,{prefix / 'lib'}", "-o", work / "app"], cwd=work)
    run([work / "app"])
