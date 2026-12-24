#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""The correction of the pinned OpenBLAS source (ext/baseline/openblas_fixes.cmake).

Runs it on small stand-in trees: no compiler, no OpenBLAS build, no network. The result in the
built libraries is checked by ext/baseline/test_gemmtr.c.

  python -I -B -m pytest tests/source_options/test_openblas_fixes.py [--cmake cmake]
"""

import os
import re
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
WRONG = 'GenerateNamedObjects("gemm.c" "RNAME" "gemmtr" ${CBLAS_FLAG})'
RIGHT = 'GenerateNamedObjects("gemmt.c" "RNAME" "gemmtr" ${CBLAS_FLAG})'
AROUND = 'set(list a;b [c])\n  # gemmtr is gemmt\n  %s\n  GenerateNamedObjects("max.c" "" "")\n'


@pytest.fixture
def source(tmp_path) -> Path:
    root = tmp_path / "given"
    (root / "interface" / "lapack").mkdir(parents=True)
    (root / "kernel").mkdir()
    (root / "CMakeLists.txt").write_text("top\n")
    (root / "kernel" / "a.c").write_text("kernel\n")
    (root / "interface" / "gemmt.c").write_text("gemmt\n")
    (root / "interface" / "lapack" / "b.c").write_text("lapack\n")
    (root / "interface" / "CMakeLists.txt").write_text(AROUND % WRONG)
    return root


@pytest.fixture
def fix(request, tmp_path):
    script = tmp_path / "fix.cmake"
    script.write_text("cmake_minimum_required(VERSION 3.18)\n"
                      f'include("{ROOT}/ext/baseline/openblas_fixes.cmake")\n'
                      '_blasius_fix_openblas_source(used "${SOURCE}" "${WORK}")\n'
                      'message(STATUS "USED=[${used}]")\n')

    def run(source: Path) -> Path:
        p = subprocess.run([request.config.getoption("--cmake"), f"-DSOURCE={source}",
                            f"-DWORK={tmp_path / 'work'}", "-P", str(script)],
                           capture_output=True, text=True, check=True)
        return Path(re.search(r"USED=\[(.*)\]", p.stdout)[1])

    return run


def contents(root: Path) -> dict[str, str]:
    return {os.path.relpath(Path(d) / f, root): (Path(d) / f).read_text()
            for d, _, files in os.walk(root, followlinks=True) for f in files}


def test_one_line_changes_and_the_given_folder_does_not(source, fix):
    before = contents(source)
    used = fix(source)
    assert used != source
    assert contents(source) == before
    assert contents(used) == before | {"interface/CMakeLists.txt": AROUND % RIGHT}


def test_a_read_only_folder_is_enough(source, fix):
    folders = [source, *(p for p in source.rglob("*") if p.is_dir())]
    for folder in folders:
        folder.chmod(0o555)
    try:
        assert RIGHT in (fix(source) / "interface" / "CMakeLists.txt").read_text()
    finally:
        for folder in folders:
            folder.chmod(0o755)


def test_a_source_without_the_defect_is_used_as_it_is(source, fix):
    (source / "interface" / "CMakeLists.txt").write_text(AROUND % RIGHT)
    assert fix(source) == source


def test_configuring_again_follows_the_source_and_rewrites_nothing(source, fix):
    corrected = fix(source) / "interface" / "CMakeLists.txt"
    os.utime(corrected, (1, 1))
    (source / "interface" / "gemmt.c").unlink()
    (source / "kernel" / "a.c").write_text("edited\n")
    (source / "new.h").write_text("new\n")
    used = fix(source)
    assert corrected.stat().st_mtime == 1, "a rewritten file makes the nested builds configure again"
    assert contents(used) == contents(source) | {"interface/CMakeLists.txt": AROUND % RIGHT}
