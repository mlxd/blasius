#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Tests for tools/ci/baseline.py: cache key and warm-cache reuse.

Builds nothing: a warm cache is simulated by a completed artefact directory.

  .venv/bin/python -B -m pytest tools/ci/test_baseline.py
"""

from __future__ import annotations

import importlib.util
import json
import os
import platform
import re
import shutil
import stat
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

import pytest

SCRIPT = Path(__file__).resolve().parent / "baseline.py"
# FC names an explicit Fortran compiler to baseline.py: keep the caller's out.
ENV = {k: v for k, v in os.environ.items() if k != "FC"}


def run(*args: str, env: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    return subprocess.run([sys.executable, "-I", str(SCRIPT), *args],
                          capture_output=True, text=True, check=True, timeout=60,
                          env=env if env is not None else ENV)


def key(*args: str, env: dict[str, str] | None = None) -> dict:
    return json.loads(run("--print-key", *args, env=env).stdout)


def tool():
    """baseline.py as a module."""
    spec = importlib.util.spec_from_file_location("baseline_tool", SCRIPT)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def fake_compiler(directory: Path, name: str, version_line: str) -> Path:
    """An executable that only answers --version, standing in for a compiler."""
    fc = directory / name
    fc.write_text(f"#!/bin/sh\necho '{version_line}'\n")
    fc.chmod(fc.stat().st_mode | stat.S_IXUSR)
    return fc


def flang_on_path(directory: Path, env: dict[str, str]) -> dict[str, str]:
    """`env` with a stand-in Flang first on PATH, so that the test needs none on the machine."""
    fake_compiler(directory, "flang", "flang version 99.0.0")
    return dict(env, PATH=f"{directory}:{env['PATH']}")


@pytest.fixture(scope="session", autouse=True)
def _fortran_for_the_platform_default(tmp_path_factory) -> None:
    """Linux defaults to Flang, other platforms to gfortran: a stand-in answers for one the machine lacks."""
    if not any(shutil.which(name, path=ENV["PATH"]) for name in ("flang", "flang-new")):
        ENV.update(flang_on_path(tmp_path_factory.mktemp("flang"), ENV))
    if not shutil.which("gfortran", path=ENV["PATH"]):
        directory = tmp_path_factory.mktemp("gfortran")
        fake_compiler(directory, "gfortran", "GNU Fortran (stand-in) 99.0.0")
        ENV["PATH"] = f"{directory}:{ENV['PATH']}"


# --- The cache key ------------------------------------------------------------


def test_same_inputs_same_key() -> None:
    assert key()["key"] == key()["key"]


def test_flag_change_changes_key() -> None:
    base = key()
    changed = key("--flags", base["inputs"]["flags"] + ";NUM_THREADS=64")
    assert base["key"] != changed["key"]
    assert base["static_key"] != changed["static_key"]


def test_inputs_cover_the_build() -> None:
    inputs = key()["inputs"]
    for field in ("openblas_version", "openblas_sha256", "platform", "compiler",
                  "flags", "threading", "target", "num_threads", "lapack",
                  "fortran_compiler", "fortran_compiler_id", "widths", "pipeline"):
        assert field in inputs
    assert key("--widths", "lp64")["key"] != key()["key"]


def test_warm_cache_is_reused_without_building(tmp_path) -> None:
    k = key("--cache-dir", str(tmp_path))["key"]
    artefact = tmp_path / "baseline" / k
    (artefact / "lib" / "blasius").mkdir(parents=True)
    (artefact / ".complete").touch()
    out = run("--cache-dir", str(tmp_path))
    assert out.stdout.strip().splitlines()[-1] == str(artefact / "lib" / "blasius")
    assert "reusing" in out.stderr
    built = [p.name for p in (tmp_path / "baseline").iterdir() if p.name != k]
    assert built == [], "a warm cache must not start a build"


# --- Build flags --------------------------------------------------------------
# The threading variant, TARGET and NUM_THREADS are in the key.


def test_threading_variants_have_distinct_keys() -> None:
    keys = {t: key("--threading", t) for t in ("pthreads", "openmp", "serial")}
    for t, k in keys.items():
        assert k["inputs"]["threading"] == t
    assert keys["pthreads"]["key"] == key()["key"], "pthreads is the default"
    assert len({k["key"] for k in keys.values()}) == 3
    assert len({k["static_key"] for k in keys.values()}) == 3


def test_target_change_changes_key() -> None:
    base = key()
    expected = {"x86_64": "NEHALEM", "amd64": "NEHALEM", "aarch64": "ARMV8", "arm64": "ARMV8"}
    assert base["inputs"]["target"] == expected.get(platform.machine().lower(), "")
    haswell = key("--flags", base["inputs"]["flags"] + ";TARGET=HASWELL")
    assert haswell["inputs"]["target"] == "HASWELL"
    assert base["key"] != haswell["key"]
    assert base["static_key"] != haswell["static_key"]


def test_cross_toolchain_target() -> None:
    # A cross build's TARGET follows the toolchain's processor, not this machine's.
    toolchain = Path(__file__).resolve().parent / "aarch64-linux-gnu.cmake"
    assert key("--toolchain", str(toolchain))["inputs"]["target"] == "ARMV8"


def test_num_threads_is_pinned() -> None:
    assert key()["inputs"]["num_threads"] == "64"


def test_warm_cache_of_a_variant_is_reused_unchanged(tmp_path) -> None:
    k = key("--cache-dir", str(tmp_path), "--threading", "serial")["key"]
    artefact = tmp_path / "baseline" / k
    (artefact / "lib" / "blasius").mkdir(parents=True)
    (artefact / ".complete").touch()
    before = sorted(p.relative_to(tmp_path) for p in tmp_path.rglob("*"))
    out = run("--cache-dir", str(tmp_path), "--threading", "serial")
    assert "reusing" in out.stderr
    assert out.stdout.strip().splitlines()[-1] == str(artefact / "lib" / "blasius")
    assert sorted(p.relative_to(tmp_path) for p in tmp_path.rglob("*")) == before, "a warm cache must be left as it was"


# --- LAPACK flavour -----------------------------------------------------------
# Changing the LAPACK flavour or the Fortran compiler changes the key.


def test_flavour_changes_key() -> None:
    c = key("--lapack", "c")
    fortran = key("--lapack", "fortran")
    assert c["inputs"]["lapack"] == "C"
    assert fortran["inputs"]["lapack"] == "Fortran"
    assert c["key"] != fortran["key"]
    assert c["static_key"] != fortran["static_key"]


def test_compiler_changes_key(tmp_path) -> None:
    gfortran = key("--lapack", "fortran", "--fortran-compiler", "gfortran")
    flang = key("--lapack", "fortran", "--fortran-compiler", "flang", env=flang_on_path(tmp_path, ENV))
    assert gfortran["inputs"]["fortran_compiler"] == "gfortran"
    assert flang["inputs"]["fortran_compiler"] == "flang"
    assert gfortran["key"] != flang["key"]
    assert gfortran["static_key"] != flang["static_key"]


def test_explicit_compiler_changes_key(tmp_path) -> None:
    # The same kind of compiler at another path (another version) is another build.
    fc = fake_compiler(tmp_path, "gfortran", "GNU Fortran (fake) 99.0.0")
    explicit = key("--lapack", "fortran", "--fc", str(fc))
    default = key("--lapack", "fortran", "--fortran-compiler", "gfortran")
    assert explicit["inputs"]["fortran_compiler"] == "gfortran"
    assert "GNU Fortran (fake) 99.0.0" in explicit["inputs"]["fortran_compiler_id"]
    assert explicit["key"] != default["key"]


def test_fc_environment_is_an_explicit_compiler(tmp_path) -> None:
    fc = fake_compiler(tmp_path, "flang-new", "flang version 99.0.0")
    inputs = key("--lapack", "fortran", env=dict(ENV, FC=str(fc)))["inputs"]
    assert inputs["fortran_compiler"] == "flang"
    assert "flang version 99.0.0" in inputs["fortran_compiler_id"]


def test_c_flavour_ignores_the_fortran_compiler() -> None:
    # C_LAPACK builds no Fortran: the compiler choice must not split its cache.
    assert key("--lapack", "c", "--fortran-compiler", "gfortran")["key"] == key("--lapack", "c", "--fortran-compiler", "flang")["key"]
    c = key("--lapack", "c")["inputs"]
    assert (c["fortran_compiler"], c["fortran_compiler_id"]) == ("", "")


def test_compiler_and_explicit_path_must_agree(tmp_path) -> None:
    fc = fake_compiler(tmp_path, "gfortran", "GNU Fortran (fake) 99.0.0")
    r = subprocess.run([sys.executable, "-I", str(SCRIPT), "--print-key", "--lapack",
                        "fortran", "--fortran-compiler", "flang", "--fc", str(fc)],
                       capture_output=True, text=True, timeout=60, env=ENV)
    assert r.returncode != 0
    assert "is gfortran, not flang" in r.stderr


def test_flang_version_changes_key(tmp_path) -> None:
    # A new Flang of the same kind (an in-place upgrade) is another build.
    a = key("--lapack", "fortran", "--fc",
            str(fake_compiler(tmp_path, "flang", "flang version 99.1.0")))
    b = key("--lapack", "fortran", "--fc",
            str(fake_compiler(tmp_path, "flang", "flang version 99.1.1")))
    assert a["inputs"]["fortran_compiler"] == b["inputs"]["fortran_compiler"]
    assert a["key"] != b["key"]
    assert a["static_key"] != b["static_key"]


def test_distribution_flang_version_line(tmp_path) -> None:
    # Debian and Ubuntu put their name before the driver's.
    fc = fake_compiler(tmp_path, "flang-new", "Debian flang-new version 99.1.7 (3+b1)")
    inputs = key("--lapack", "fortran", "--fc", str(fc))["inputs"]
    assert inputs["fortran_compiler"] == "flang"


def test_flang_below_floor_is_refused(tmp_path) -> None:
    fc = fake_compiler(tmp_path, "flang", "flang version 1.0.0")
    r = subprocess.run([sys.executable, "-I", str(SCRIPT), "--print-key", "--lapack",
                        "fortran", "--fc", str(fc)],
                       capture_output=True, text=True, timeout=60, env=ENV)
    assert r.returncode != 0
    assert re.search(r"is LLVM Flang 1 .*below the floor of \d+", r.stderr)
    assert "--fortran-compiler gfortran" in r.stderr
    assert "--lapack c" in r.stderr


def test_missing_flang_is_an_error_not_a_fallback(tmp_path) -> None:
    # PATH with gfortran but no Flang: the Flang default fails, naming both
    # escapes, and gfortran is not picked in its place.
    fake_compiler(tmp_path, "gfortran", "GNU Fortran (fake) 99.0.0")
    env = dict(ENV, PATH=str(tmp_path))
    r = subprocess.run([sys.executable, "-I", str(SCRIPT), "--print-key", "--lapack",
                        "fortran", "--fortran-compiler", "flang"],
                       capture_output=True, text=True, timeout=60, env=env)
    assert r.returncode != 0
    assert "LLVM Flang (flang or flang-new) was not found" in r.stderr
    assert "--fortran-compiler gfortran" in r.stderr
    assert "--lapack c" in r.stderr
    # Either escape works without Flang.
    gf = key("--lapack", "fortran", "--fortran-compiler", "gfortran", env=env)
    assert gf["inputs"]["fortran_compiler"] == "gfortran"
    assert key("--lapack", "c", env=env)["inputs"]["lapack"] == "C"


def test_unsupported_compiler_is_refused(tmp_path) -> None:
    # Classic Flang and AOCC Flang identify as clang-based "flang"; only LLVM Flang is supported.
    fc = fake_compiler(tmp_path, "flang", "AMD clang version 17.0.6 (CLANG: AOCC_5.0.0)")
    r = subprocess.run([sys.executable, "-I", str(SCRIPT), "--print-key", "--lapack",
                        "fortran", "--fc", str(fc)],
                       capture_output=True, text=True, timeout=60, env=ENV)
    assert r.returncode != 0
    assert "LLVM Flang" in r.stderr


# --- The manylinux Flang baseline ---------------------------------------------
# The Linux wheel baseline (--manylinux-flang): the key is the pins.

linux_wheel = pytest.mark.skipif(
    sys.platform != "linux" or platform.machine().lower() not in ("x86_64", "amd64", "aarch64", "arm64"),
    reason="the wheel baseline is Linux x86_64 and aarch64")


def llvm_pins() -> dict[str, str]:
    out = {}
    for line in (Path(__file__).resolve().parents[2] / "ext" / "baseline" / "llvm.pin").read_text().splitlines():
        if "=" in line and not line.startswith("#"):
            k, v = line.split("=", 1)
            out[k] = v
    return out


@linux_wheel
def test_key_names_the_release_and_the_sysroot() -> None:
    pins = llvm_pins()
    arch = "aarch64" if platform.machine().lower() in ("aarch64", "arm64") else "x86_64"
    inputs = key("--manylinux-flang")["inputs"]
    assert (inputs["lapack"], inputs["fortran_compiler"]) == ("Fortran", "flang")
    assert pins["version"] in inputs["llvm_release"]
    assert pins[f"{arch}_sha256"] in inputs["llvm_release"]
    assert inputs["sysroot_image"] == pins[f"sysroot_image_{arch}"]
    assert "llvm-release" in inputs["compiler"]
    assert "libc6-dev" in inputs["stage_packages"], "OpenBLAS's AVX-512 check needs C headers"


def test_stage_packages() -> None:
    mod = tool()
    assert "libquadmath0" in mod.stage_packages("x86_64").split()
    assert "libquadmath0" not in mod.stage_packages("aarch64"), "Ubuntu has no such package for aarch64"


@linux_wheel
def test_key_does_not_depend_on_the_machine_compilers(tmp_path) -> None:
    # The wheel container has no Flang and the stage container has no PATH one:
    # the key comes from the pins alone.
    fake_compiler(tmp_path, "flang", "flang version 99.0.0")
    with_flang = key("--manylinux-flang", env=dict(ENV, PATH=f"{tmp_path}:{os.environ['PATH']}"))
    assert with_flang["key"] == key("--manylinux-flang", env=dict(ENV, PATH="/usr/bin"))["key"]


@linux_wheel
def test_differs_from_the_host_flang_baseline() -> None:
    assert key("--manylinux-flang")["static_key"] != key("--lapack", "fortran")["static_key"]


def test_other_baselines_are_refused() -> None:
    for extra in (["--lapack", "c"], ["--fortran-compiler", "gfortran"], ["--fc", "flang"]):
        r = subprocess.run([sys.executable, "-I", str(SCRIPT), "--print-key", "--manylinux-flang", *extra],
                           capture_output=True, text=True, timeout=60, env=ENV)
        assert r.returncode != 0, extra
        assert "--manylinux-flang is Fortran LAPACK" in r.stderr


@linux_wheel
def test_warm_cache_is_reused_and_reuse_only_never_builds(tmp_path) -> None:
    r = subprocess.run([sys.executable, "-I", str(SCRIPT), "--cache-dir", str(tmp_path), "--manylinux-flang",
                        "--reuse-only"], capture_output=True, text=True, timeout=60, env=ENV)
    assert r.returncode != 0, "a cold cache must be an error, not a build"
    assert "Nothing falls back to another baseline" in r.stderr
    k = key("--cache-dir", str(tmp_path), "--manylinux-flang")["key"]
    artefact = tmp_path / "baseline" / k
    (artefact / "lib" / "blasius").mkdir(parents=True)
    (artefact / ".complete").touch()
    out = run("--cache-dir", str(tmp_path), "--manylinux-flang", "--reuse-only")
    assert out.stdout.strip().splitlines()[-1] == str(artefact / "lib" / "blasius")


@linux_wheel
def test_toolchain_file_points_both_compilers_at_the_sysroot() -> None:
    mod = tool()
    text = mod.StagePins().toolchain_text()
    assert 'CMAKE_C_FLAGS_INIT "${_blasius_sysroot_flags}"' in text
    assert 'CMAKE_Fortran_FLAGS_INIT "${_blasius_sysroot_flags}"' in text
    assert "--sysroot=/stage/sysroot/" in text
    assert "--gcc-install-dir=" in text
    # The sysroot never carries the gcc toolset's Fortran, quadmath or OpenMP runtimes.
    assert "libgfortran* libquadmath* libgomp*" in mod.SYSROOT_SCRIPT


def test_missing_cores_names_the_kernel_tables_a_library_lacks() -> None:
    mod = tool()
    listed = next(line.split()[1:] for line in (mod.BASELINE_SRC / "openblas_cores.txt").read_text().splitlines()
                  if line.startswith("x86_64 "))
    assert "SKYLAKEX" in listed
    nm = "".join(f"0000000000001000 d gotoblas_{core}\n" for core in listed)
    assert mod.missing_cores("x86_64", nm) == []
    assert mod.missing_cores("x86_64", nm.replace("gotoblas_SKYLAKEX\n", "gotoblas_SKYLAKEX_init\n")) == ["SKYLAKEX"]
    assert mod.missing_cores("riscv64", "") == [], "a processor that is not listed is not checked"


FAKE_CMAKE = """#!/bin/sh
# Stand-in for cmake: logs the call, fakes the install step, builds nothing.
echo "$@" >> "$FAKE_CMAKE_LOG"
for a in "$@"; do
  case "$a" in -DCMAKE_INSTALL_PREFIX=*) prefix="${a#-DCMAKE_INSTALL_PREFIX=}"; echo "$prefix" > "$FAKE_CMAKE_LOG.prefix";; esac
done
if [ "$1" = "--install" ]; then
  p=$(cat "$FAKE_CMAKE_LOG.prefix"); mkdir -p "$p/lib/blasius"; : > "$p/lib/blasius/libfake.so"
fi
"""


# --- Checkout independence ----------------------------------------------------
# Two copies of the repo at different absolute paths share one cache.


@dataclass
class Checkouts:
    """Copies a and b of the repo's baseline files under `tmp`, a stand-in cmake on PATH logging to `log`."""

    tmp: Path
    log: Path
    env: dict[str, str]
    cache: str

    def baseline(self, co: str, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, "-I", str(self.tmp / co / "tools" / "ci" / "baseline.py"),
             "--cache-dir", self.cache, *args],
            capture_output=True, text=True, check=True, timeout=60, env=self.env)

    def calls(self) -> list[str]:
        return self.log.read_text().splitlines() if self.log.exists() else []


@pytest.fixture
def checkouts(tmp_path) -> Checkouts:
    repo = Path(__file__).resolve().parents[2]
    for name in ("a", "b"):
        co = tmp_path / name
        (co / "tools" / "ci").mkdir(parents=True)
        shutil.copy(SCRIPT, co / "tools" / "ci" / "baseline.py")
        shutil.copytree(repo / "ext" / "baseline", co / "ext" / "baseline")
    bin_ = tmp_path / "bin"
    bin_.mkdir()
    (bin_ / "cmake").write_text(FAKE_CMAKE)
    (bin_ / "cmake").chmod(0o755)
    log = tmp_path / "cmake.log"
    env = dict(ENV, PATH=f"{bin_}:{os.environ['PATH']}", FAKE_CMAKE_LOG=str(log))
    return Checkouts(tmp_path, log, env, str(tmp_path / "cache"))


def test_second_checkout_reuses_the_cache(checkouts) -> None:
    first = checkouts.baseline("a")
    built = checkouts.calls()
    assert built, "the first run must build"
    second = checkouts.baseline("b")
    assert "reusing" in second.stderr
    assert checkouts.calls() == built, "a warm cache must not invoke cmake"
    assert first.stdout.strip().splitlines()[-1] == second.stdout.strip().splitlines()[-1]


def test_key_is_the_same_from_both_checkouts(checkouts) -> None:
    ka = json.loads(checkouts.baseline("a", "--print-key").stdout)
    kb = json.loads(checkouts.baseline("b", "--print-key").stdout)
    assert ka == kb


@linux_wheel
def test_llvm_pin_change_changes_the_wheel_baseline_key(checkouts) -> None:
    before = json.loads(checkouts.baseline("a", "--print-key", "--manylinux-flang").stdout)
    pin = checkouts.tmp / "b" / "ext" / "baseline" / "llvm.pin"
    pin.write_text(pin.read_text().replace("version=23.", "version=24.", 1))
    after = json.loads(checkouts.baseline("b", "--print-key", "--manylinux-flang").stdout)
    assert before["key"] != after["key"]
    assert before["static_key"] != after["static_key"]


@pytest.mark.parametrize("script", ["rename.cmake", "openblas_fixes.cmake"])
def test_pipeline_content_change_changes_key(checkouts, script) -> None:
    before = json.loads(checkouts.baseline("a", "--print-key").stdout)
    with open(checkouts.tmp / "b" / "ext" / "baseline" / script, "a") as f:
        f.write("\n# changed\n")
    after = json.loads(checkouts.baseline("b", "--print-key").stdout)
    assert before["key"] != after["key"]
    assert before["static_key"] == after["static_key"]


def test_platform_defaults_file(checkouts) -> None:
    """lapack/platform_defaults.txt sets the flavour and compiler for its platform."""
    checkouts.env = flang_on_path(checkouts.tmp / "bin", checkouts.env)
    plat = f"{sys.platform}-{platform.machine()}".lower()
    defaults = checkouts.tmp / "b" / "ext" / "baseline" / "lapack" / "platform_defaults.txt"
    with open(defaults, "a") as f:
        f.write(f"\n{plat} Fortran flang\n")
    listed = json.loads(checkouts.baseline("b", "--print-key").stdout)["inputs"]
    assert (listed["lapack"], listed["fortran_compiler"]) == ("Fortran", "flang")
    # An explicit choice beats the platform default.
    c = json.loads(checkouts.baseline("b", "--print-key", "--lapack", "c").stdout)["inputs"]
    assert c["lapack"] == "C"
    gf = json.loads(checkouts.baseline("b", "--print-key", "--fortran-compiler", "gfortran").stdout)
    assert gf["inputs"]["fortran_compiler"] == "gfortran"


def test_unlisted_platform_defaults_to_c_and_gfortran(checkouts) -> None:
    defaults = checkouts.tmp / "a" / "ext" / "baseline" / "lapack" / "platform_defaults.txt"
    defaults.write_text("# nothing listed\n")
    inputs = json.loads(checkouts.baseline("a", "--print-key").stdout)["inputs"]
    assert inputs["lapack"] == "C"
    fortran = json.loads(checkouts.baseline("a", "--print-key", "--lapack", "fortran").stdout)
    assert fortran["inputs"]["fortran_compiler"] == "gfortran"


def test_fortran_build_passes_flavour_and_compiler_to_cmake(checkouts) -> None:
    checkouts.env = flang_on_path(checkouts.tmp / "bin", checkouts.env)
    checkouts.baseline("a", "--lapack", "fortran", "--fortran-compiler", "flang")
    cfg = [c for c in checkouts.calls() if c.startswith("-S")][0].split()
    assert "-DBLASIUS_LAPACK_FLAVOUR=Fortran" in cfg
    assert "-DBLASIUS_FORTRAN_COMPILER=flang" in cfg


def test_threading_is_passed_to_cmake(checkouts) -> None:
    checkouts.baseline("a", "--threading", "serial")
    cfg = [c for c in checkouts.calls() if c.startswith("-S")][0].split()
    assert "-DBLASIUS_BASELINE_THREADING=serial" in cfg


def test_build_tree_source_path_is_stable_across_checkouts(checkouts) -> None:
    checkouts.baseline("a")
    with open(checkouts.tmp / "b" / "ext" / "baseline" / "rename.cmake", "a") as f:
        f.write("\n# changed\n")
    checkouts.baseline("b")  # new key, same static key: reuses the build tree
    sources = {c.split()[c.split().index("-S") + 1]
               for c in checkouts.calls() if c.startswith("-S")}
    assert len(sources) == 1, sources
    assert not any(str(checkouts.tmp / n) in s for s in sources for n in "ab")


