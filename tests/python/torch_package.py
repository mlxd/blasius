# SPDX-License-Identifier: Apache-2.0
"""Build the `blasius-torch` wheel (python/addons/torch) and check it. Linux on x86_64.

Run with pytest by tests/python/torch.cmake, like wheel_check.py, whose wheel it uses:

    build     the wheel builds from the package's own files, with neither PyTorch nor its headers, and
              is what it should be; then both wheels, the pinned pytest and two counting providers
              (torch_counting.c) go to <work>/torch, for the others
    ask       one test_ask_<case> of torch_check.py: when BLASius serves PyTorch. Needs no PyTorch
    with      one other test of torch_check.py, with the interpreter `--fixture torch=<python>` of an
              environment that has PyTorch, NumPy and SciPy. Nothing is installed there: the wheels
              come first on PYTHONPATH
"""

from __future__ import annotations

import re
import shutil
import stat
import sys
import tomllib
import zipfile
from pathlib import Path

import pytest
from wheel_check import (HERE, INNER_PYTEST, cases, child_env, fresh_dir, install_pytest, load_state, make_venv,
                         need_tooling, run, run_inner, soversion_of)

ASK = [c for c in cases("torch_check.py") if c.startswith("ask_")]
WITH = [c for c in cases("torch_check.py") if not c.startswith("ask_")]
LIBRARY = "_blasius_torch/libblasius_torch.so"


def listed_names(src: Path) -> list[str]:
    text = (src / "python" / "addons" / "torch" / "names.txt").read_text()
    return re.findall(r"^[a-z]\w*$", text, re.M)


def test_build(a) -> None:
    need_tooling()
    src, work = Path(a.src), Path(a.work) / "torch"
    project = tomllib.loads((src / "python" / "addons" / "torch" / "pyproject.toml").read_text())
    version = project["project"]["version"]  # its own, not that of blasius
    soname = f"libblasius.so.{soversion_of(a.version)}"
    assert f"--exclude {soname} " in project["tool"]["cibuildwheel"]["linux"]["repair-wheel-command"]
    state = load_state(Path(a.work))
    fresh_dir(work)

    # A copy, so that nothing outside the package's folder can help. LICENSE is a link in the repository.
    shutil.copytree(src / "python" / "addons" / "torch", work / "source")
    site = Path(state["site"])  # the installed blasius wheel, which the build links to
    run([sys.executable, "-m", "pip", "wheel", work / "source", "--no-build-isolation", "--no-deps", "--no-index",
         "-w", work / "dist"], env=child_env(PYTHONPATH=str(site)), cwd=work)
    (wheel,) = (work / "dist").iterdir()
    assert wheel.name == f"blasius_torch-{version}-py3-none-linux_x86_64.whl"
    assert wheel.stat().st_size < 100_000, f"{wheel.name} has {wheel.stat().st_size} bytes"
    with zipfile.ZipFile(wheel) as zf:
        info = f"blasius_torch-{version}.dist-info"
        files = {i.filename for i in zf.infolist() if not i.filename.startswith(info)}
        assert files == {"_blasius_torch/__init__.py", LIBRARY}
        assert not any(stat.S_ISLNK(i.external_attr >> 16) for i in zf.infolist())
        assert zf.read(f"{info}/licenses/LICENSE") == (src / "LICENSE").read_bytes()
        metadata = zf.read(f"{info}/METADATA").decode()
        assert re.search(r"^Requires-Dist: blasius\b", metadata, re.M)
        assert zf.read(f"{info}/entry_points.txt").decode().split() == ["[blasius.dropin]", "torch", "=", "_blasius_torch"]

    packages = work / "packages"
    py = make_venv(Path(sys.executable), work / "venv")
    install_pytest(py, src, Path(a.work))
    house = Path(a.work) / "pytest-wheels"
    run([py, "-m", "pip", "install", "--quiet", "--no-index", "--find-links", house, "--target", packages, "--no-deps",
         state["wheel"], wheel, *house.glob("*.whl")], env=child_env())
    dynamic = run([a.readelf, "-dW", packages / LIBRARY])
    needed = set(re.findall(r"NEEDED.*\[(.+)\]", dynamic))
    assert needed <= {soname, "libc.so.6"}, needed
    assert "[$ORIGIN/../blasius/lib]" in dynamic
    names = listed_names(src)
    assert names == sorted(set(names)), "names.txt is not in order"
    exported = {line.split()[-1] for line in run(["nm", "-D", "--defined-only", packages / LIBRARY]).splitlines()}
    assert exported == {*names, "blasius_dropin_library"}

    baseline = packages / "blasius" / "lib" / "blasius" / "libblasius_openblas_lp64.so"
    (work / "names.inc").write_text("".join(f"COUNTED({name})\n" for name in names))
    for which in "ab":
        run([a.cc, "-O2", "-fPIC", "-shared", "-Wall", "-Wextra", "-Werror", f"-I{work}",
             f'-DCOUNTED_LIBRARY="{baseline}"', '-DCOUNTED_PREFIX="blasius_lp64_"', HERE / "torch_counting.c",
             "-o", work / f"libcount_{which}.so", "-ldl"])


def check(a, python: str, case: str) -> None:
    work = Path(a.work) / "torch"
    label = f"{Path(python).parents[1].name}-{case}"
    case_dir = fresh_dir(work / "cases" / label)
    env = child_env(BLASIUS_CONFIG="", PYTHONPATH=str(work / "packages"), OMP_NUM_THREADS="4",
                    TORCHINDUCTOR_CACHE_DIR=str(case_dir / "inductor"))
    cmd = [python, *INNER_PYTEST, f"{HERE / 'torch_check.py'}::test_{case}", f"--basetemp={case_dir / 'tmp'}",
           *[f"--fixture=count_{which}={work / f'libcount_{which}.so'}" for which in "ab"]]
    run_inner(cmd, env, case_dir, f"torch case {case} ({python})")


@pytest.mark.parametrize("case", ASK)
def test_ask(a, case) -> None:
    check(a, str(Path(a.work) / "torch" / "venv" / "bin" / "python"), case)


@pytest.mark.parametrize("case", WITH)
def test_with(a, fx, case) -> None:
    check(a, fx["torch"], case)
