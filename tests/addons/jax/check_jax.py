# SPDX-License-Identifier: Apache-2.0
"""Build the `blasius-jax` wheel and check it with several versions of JAX (CTest label `jax`).

Run with pytest by CMakeLists.txt beside this file, with the tooling venv's interpreter:

    wheel              [fixture] build the wheel from python/addons/jax against the wheel of
                       python.wheel_build, in an environment of its own
    contents           its files, metadata and size; what the library exports and needs
    offline            a file with the wrong SHA-256 is refused, and the right files are not
                       downloaded again
    install[version]   [fixture] a new environment with that jaxlib, NumPy, SciPy and the two wheels
    jax[version-case]  one test of jax_cases.py in that environment

Offline, a check that can't fetch what it needs reports Skipped, with the reason.
"""

from __future__ import annotations

import json
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
PACKAGE = ROOT / "python" / "addons" / "jax"
sys.path[:0] = [str(ROOT / "tests" / "python"), str(ROOT / "tools")]
import set_version  # noqa: E402
from wheel_check import INNER_PYTEST, child_env, install_pytest, load_state, make_venv, run, run_inner, skip  # noqa: E402

# Version of jaxlib, and the newest Python with wheels for it ("" for this one).
VERSIONS = {line.split()[0]: "".join(line.split()[1:]) for line in (HERE / "jax_versions.txt").read_text().splitlines()
            if line and not line.startswith("#")}
CASES = re.findall(r"^def test_(\w+)\(", (HERE / "jax_cases.py").read_text(), re.M)
PIP = ["-m", "pip", "--disable-pip-version-check", "--quiet"]


def fetch(cmd: list, what: str) -> None:
    """A pip command that needs the network."""
    p = subprocess.run([str(c) for c in cmd], env=child_env(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(p.stdout)
    if p.returncode and re.search(r"NewConnectionError|NameResolutionError|Temporary failure in name resolution", p.stdout):
        skip(f"could not fetch {what} (offline)")
    assert p.returncode == 0, f"fetching {what} failed with {p.returncode}"


def the_wheel(work: Path) -> Path:
    (wheel,) = (work / "dist").glob("blasius_jax-*.whl")
    return wheel


def build(work: Path, *options: str) -> subprocess.CompletedProcess:
    python = work / "tool" / "bin" / "python"
    cmd = [python, *PIP, "wheel", PACKAGE, "--no-build-isolation", "--no-deps", "--no-index", "-w", work / "dist",
           "-C", f"cmake.define.BLASIUS_JAX_DOWNLOADS={work / 'downloads'}", *options]
    return subprocess.run([str(c) for c in cmd], env=child_env(CMAKE_BUILD_PARALLEL_LEVEL="4"), stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True)


def test_wheel(option) -> None:
    work = option("--work")
    work.mkdir(parents=True, exist_ok=True)
    python = make_venv(Path(sys.executable), work / "tool")
    pins = [line for line in (ROOT / "tools/ci/requirements-dev.txt").read_text().splitlines()
            if line.startswith(("scikit-build-core==", "ninja=="))]
    fetch([python, *PIP, "install", *pins, "cmake>=3.28"], "the build tools")
    run([python, *PIP, "install", "--no-index", "--no-deps", load_state(option("--wheel-work"))["wheel"]], env=child_env())
    shutil.rmtree(work / "dist", ignore_errors=True)
    p = build(work, "-C", f"build-dir={work / 'build'}")
    print(p.stdout)
    if "Can't download" in p.stdout and re.search("resolve host(name)?|connect to server", p.stdout):
        skip("could not download the pinned sources (offline)")
    assert p.returncode == 0, "the wheel build failed"


def test_contents(option, tmp_path) -> None:
    wheel = the_wheel(option("--work"))
    assert re.fullmatch(r"blasius_jax-[\d.]+(dev\d+)?-py3-none-(many)?linux_\w+\.whl", wheel.name), wheel.name
    with zipfile.ZipFile(wheel) as z:
        z.extractall(tmp_path)
        names = {n for n in z.namelist() if ".dist-info/" not in n}
    assert names == {"_blasius_jax/__init__.py", "_blasius_jax/libblasius_jax.so"}
    (info,) = tmp_path.glob("*.dist-info")
    assert (info / "entry_points.txt").read_text().split() == ["[blasius.dropin]", "jaxlib.lapack", "=", "_blasius_jax"]
    assert {p.name for p in (info / "licenses").iterdir()} == {"LICENSE", "NOTICE"}
    library = tmp_path / "_blasius_jax" / "libblasius_jax.so"
    print(f"{wheel.name}: {wheel.stat().st_size / 1e6:.2f} MB, the library {library.stat().st_size / 1e6:.2f} MB")
    assert wheel.stat().st_size < 3e6

    # The handlers and nothing else: no Abseil, which jaxlib has a copy of too, and no BLAS name.
    symbols = run([option("--readelf"), "--dyn-syms", "-W", library]).splitlines()
    rows = [line.split() for line in symbols if re.match(r"\s*\d+:", line)]
    exported = {r[7] for r in rows if len(r) > 7 and r[6] != "UND"}
    assert len(exported) == 60 and all(re.fullmatch(r"lapack_\w+_ffi", name) for name in exported), sorted(exported)
    missing = [r[7] for r in rows if len(r) > 7 and r[6] == "UND"]
    assert not [name for name in missing if "absl" in name], missing
    dynamic = run([option("--readelf"), "-dW", library])
    needed = set(re.findall(r"\(NEEDED\).*\[(.+)\]", dynamic))
    series = set_version.stated((ROOT / "CMakeLists.txt").read_text()).series
    assert f"libblasius.so.{series}" in needed
    allowed = r"libblasius\.so\.[\d.]+|(libc|libm|libstdc\+\+|libgcc_s|ld-linux[-\w]*)\.so\.\d+"
    assert not [n for n in needed if not re.fullmatch(allowed, n)], needed
    assert re.findall(r"\(RUNPATH\).*\[(.+)\]", dynamic) == ["$ORIGIN/../blasius/lib"]


def test_offline(option, tmp_path) -> None:
    """The downloads: a changed file is refused, and with the right ones nothing is downloaded."""
    work = tmp_path / "work"
    work.mkdir()
    (work / "tool").symlink_to(option("--work") / "tool")
    shutil.copytree(option("--work") / "downloads", work / "downloads")
    changed = work / "downloads" / "jax" / "jaxlib" / "cpu" / "lapack_kernels.cc"
    text = changed.read_text()
    with pytest.MonkeyPatch.context() as patch:
        patch.setenv("https_proxy", "http://127.0.0.1:9")  # nothing answers there: every download fails
        changed.write_text(text + "\n")
        p = build(work)
        assert p.returncode and "Can't download" in p.stdout and "lapack_kernels.cc" in p.stdout, p.stdout
        changed.write_text(text)
        p = build(work)
        assert p.returncode == 0, p.stdout


@pytest.mark.parametrize("version", VERSIONS)
def test_install(version, option) -> None:
    work = option("--work")
    base = Path(sys.executable)
    if VERSIONS[version] and sys.version_info[:2] > tuple(map(int, VERSIONS[version].split("."))):
        if not option("--other-python"):
            skip(f"jaxlib {version} has no wheel for Python newer than {VERSIONS[version]}, and none is installed")
        base = Path(option("--other-python"))
    python = make_venv(base, work / f"jax-{version}")
    pins = [line for line in (ROOT / "tests/python/dropin_requirements.txt").read_text().splitlines()
            if line.startswith(("numpy==", "scipy=="))]
    # flatbuffers is what jax.export needs.
    fetch([python, *PIP, "install", "--only-binary", ":all:", f"jax=={version}", f"jaxlib=={version}", *pins, "flatbuffers"],
          f"jax {version}")
    # Without the dependencies: this tree's blasius may still have the version of the last release,
    # which the add-on does not accept.
    run([python, *PIP, "install", "--no-index", "--no-deps", load_state(option("--wheel-work"))["wheel"], the_wheel(work)],
        env=child_env())
    install_pytest(python, ROOT, work)
    (work / f"jax-{version}.json").write_text(json.dumps({"python": str(python)}))


@pytest.mark.parametrize("case", CASES)
@pytest.mark.parametrize("version", VERSIONS)
def test_jax(version, case, option, tmp_path) -> None:
    state = option("--work") / f"jax-{version}.json"
    assert state.exists(), f"{state} is missing: the install fixture did not run"
    run_inner([json.loads(state.read_text())["python"], *INNER_PYTEST, f"{HERE / 'jax_cases.py'}::test_{case}",
               f"--provider={option('--provider')}"], child_env(JAX_PLATFORMS="cpu"), tmp_path, f"{case} with jaxlib {version}")
