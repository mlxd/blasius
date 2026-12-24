#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""check_codegen.py leaves the source tree untouched.

lint.codegen runs in parallel with lint.reuse, lint.format and lint.clang-tidy,
which all read the tree. A check that regenerates the outputs in place leaves
each one empty or half-written for a moment, and a reader that lands in that
window fails (reuse once saw a generated file with no licence header). This
test records every generated file's inode, size and mtime, runs
check_codegen.py, and requires all of them unchanged and the check itself to
pass. The lint harness runs check_codegen.py with /usr/bin/python3, and passes
that here as --tool-python:

  .venv/bin/python -B -m pytest tools/ci/test_check_codegen.py [--venv DIR] [--tool-python PY]
                                                       [--ref-lapack DIR]
"""

import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from check_codegen import GENERATORS, ROOT  # noqa: E402


def outputs() -> list[Path]:
    return [ROOT / o for outs in GENERATORS.values() for o in outs]


def snapshot() -> dict:
    return {p: (s.st_ino, s.st_size, s.st_mtime_ns) for p in outputs() for s in [p.stat()]}


def test_check_codegen_leaves_tree_untouched(request, ref_lapack_dir):
    before = snapshot()
    r = subprocess.run([request.config.getoption("--tool-python"), str(HERE / "check_codegen.py"),
                        "--venv", str(request.config.getoption("--venv")), "--ref-lapack", str(ref_lapack_dir)])
    touched = [str(p.relative_to(ROOT)) for p, s in snapshot().items() if s != before[p]]
    assert not touched, f"check_codegen.py wrote {touched}"
    assert r.returncode == 0, f"check_codegen.py exited {r.returncode}"
