#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Unit tests for run_clang_tidy.py: which outcomes of clang-tidy count as clean.

A shell script stands in for clang-tidy, on a compile database with one local
source. Run with the repo tooling venv:

  .venv/bin/python -m pytest tools/ci/test_run_clang_tidy.py
"""

import json
import subprocess
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
SOURCE = HERE.parents[1] / "src" / "lint" / "public_headers.cpp"


@pytest.mark.parametrize(("body", "expected"), [
    ("exit 0", 0),
    # Diagnostics: ours count, those in third-party code don't.
    (f"echo '{SOURCE}:1:1: warning: planted [check]'; exit 0", 1),
    ("echo '/usr/include/other.h:1:1: error: planted [check]'; exit 1", 0),
    # Not analysed: the kernel killed it (out of memory), it crashed, or it gave up.
    ("kill -KILL $$", 1),
    ("echo '/usr/include/other.h:1:1: warning: planted [check]'; kill -SEGV $$", 1),
    ("echo 'error: no such option' >&2; exit 1", 1),
    ("exit 1", 1),
], ids=["clean", "ours", "third-party", "killed", "crashed", "refused", "silent"])
def test_outcome(tmp_path, body, expected):
    tidy = tmp_path / "clang-tidy"
    tidy.write_text(f"#!/bin/sh\n{body}\n")
    tidy.chmod(0o755)
    (tmp_path / "compile_commands.json").write_text(
        json.dumps([{"directory": str(tmp_path), "file": str(SOURCE), "command": "c++"}]))
    run = subprocess.run([sys.executable, str(HERE / "run_clang_tidy.py"), "--clang-tidy", str(tidy),
                          "--build-dir", str(tmp_path)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    assert run.returncode == expected, run.stdout
    assert expected == 0 or str(SOURCE) in run.stdout


def test_assembler_is_left_out(tmp_path):
    """An assembler source is in the compile database too, and clang-tidy cannot read it."""
    tidy = tmp_path / "clang-tidy"
    tidy.write_text("#!/bin/sh\nfor f; do :; done\ncase \"$f\" in *.S) exit 1 ;; esac\n")
    tidy.chmod(0o755)
    trampolines = HERE.parents[1] / "src" / "mgr" / "fortran_trampolines.S"
    (tmp_path / "compile_commands.json").write_text(
        json.dumps([{"directory": str(tmp_path), "file": str(f), "command": "c++"} for f in (SOURCE, trampolines)]))
    run = subprocess.run([sys.executable, str(HERE / "run_clang_tidy.py"), "--clang-tidy", str(tidy),
                          "--build-dir", str(tmp_path)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    assert run.returncode == 0, run.stdout
    assert "1 files, clean" in run.stdout
