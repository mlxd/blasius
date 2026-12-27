#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""tools/generate_sources.py, which writes the sources a build needs and the repository does not
hold: the same bytes every time, no file touched without a change, and what this build has.

Everything is written under pytest's tmp_path; the source tree is not touched.

  .venv/bin/python -B -m pytest tools/ci/test_generate_sources.py [--ref-lapack DIR] [--generated DIR]
"""

import ast
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
TOOLS = ROOT / "tools"
sys.path.insert(0, str(TOOLS))
import generate_sources as gen  # noqa: E402


def run(out: Path, *args, script: Path = TOOLS / "generate_sources.py"):
    return subprocess.run([sys.executable, "-B", str(script), "--out", str(out), *map(str, args)], capture_output=True, text=True)


def files(tree: Path) -> dict[str, bytes]:
    return {p.relative_to(tree).as_posix(): p.read_bytes() for p in tree.rglob("*") if p.is_file()}


@pytest.fixture(scope="module")
def tree(tmp_path_factory, ref_lapack_dir) -> Path:
    out = tmp_path_factory.mktemp("generated")
    r = run(out, "--ref-lapack", ref_lapack_dir)
    assert r.returncode == 0, r.stderr
    return out


def test_every_output_is_written(tree):
    assert sorted(files(tree)) == sorted(gen.outputs(True))
    assert sorted(g for stage in gen.STAGES for g in stage) == sorted(gen.GENERATORS)


def test_the_build_has_these_files(request, tree):
    """The generated tree of the build this test belongs to, as CMake left it."""
    generated = request.config.getoption("--generated")
    if generated is None:
        pytest.skip("no --generated")
    assert files(generated) == files(tree)


def test_none_is_in_the_source_tree():
    """A copy there would be compiled in place of the generated one."""
    assert [o for o in gen.outputs(True) if (ROOT / o).exists()] == []


def test_a_second_run_touches_nothing(tree, ref_lapack_dir):
    before = {p: p.stat().st_mtime_ns for p in tree.rglob("*") if p.is_file()}
    text = files(tree)
    r = run(tree, "--ref-lapack", ref_lapack_dir)
    assert r.returncode == 0, r.stderr
    assert r.stdout == f"{len(text)} generated files, 0 changed\n"
    assert files(tree) == text
    assert {p: p.stat().st_mtime_ns for p in tree.rglob("*") if p.is_file()} == before


def test_an_edited_file_is_restored_and_a_stale_one_removed(tmp_path, tree, ref_lapack_dir):
    out = tmp_path / "out"
    shutil.copytree(tree, out)
    (out / "include/blasius/redirect.h").write_text("edited\n")
    (out / "include/blasius/old.inc").write_text("stale\n")
    r = run(out, "--ref-lapack", ref_lapack_dir)
    assert r.stdout == f"{len(gen.outputs(True))} generated files, 2 changed\n", r.stderr
    assert files(out) == files(tree)


def test_without_reference_lapack(tmp_path, tree):
    r = run(tmp_path)
    assert r.returncode == 0, r.stderr
    have, whole = files(tmp_path), files(tree)
    assert set(whole) - set(have) == gen.NEEDS_REF_LAPACK
    assert all(whole[name] == data for name, data in have.items())


def test_a_failed_generator_leaves_the_tree_alone(tmp_path):
    """On a copy of the tools whose C header table has lost its first prototype's name."""
    copy = tmp_path / "copy"
    shutil.copytree(TOOLS, copy / "tools", ignore=shutil.ignore_patterns("ci"))
    shutil.copytree(ROOT / "include", copy / "include")
    (copy / "ext").mkdir()
    shutil.copy(ROOT / "ext/ref-lapack.arguments", copy / "ext")
    out = tmp_path / "out"
    assert run(out, script=copy / "tools/generate_sources.py").returncode == 0
    before = files(out)
    header = copy / "include/ref_headers/cblas.h"
    header.write_text(header.read_text().replace("cblas_dgemm(", "cblas_other("))
    r = run(out, script=copy / "tools/generate_sources.py")
    assert r.returncode == 1
    assert "cblas_dgemm" in r.stderr and "gen_fortran_modules.py failed" in r.stderr
    assert files(out) == before


@pytest.mark.parametrize("script", ["generate_sources.py", "generated_tree.py", "ref_lapack.py", "gen_fortran_names.py", *gen.GENERATORS])
def test_python_3_9_reads_it(script):
    """The oldest Python a build may use. Annotations may be newer: they are not evaluated."""
    text = (TOOLS / script).read_text()
    ast.parse(text, feature_version=(3, 9))
    assert "from __future__ import annotations\n" in text
