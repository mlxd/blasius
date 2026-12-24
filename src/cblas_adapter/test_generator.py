#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""tools/gen_cblas_adapter.py is deterministic, and a netlib wrapper edited into
an unknown shape fails generation with the routine named.

Everything is written under pytest's tmp_path; the source tree is not touched.

  python -I -B -m pytest src/cblas_adapter/test_generator.py [--ref-lapack DIR]
"""

import shutil
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
GEN = ROOT / "tools" / "gen_cblas_adapter.py"
OUT = Path("src/cblas_adapter/generated")
sys.path.insert(0, str(ROOT / "tools"))
import generate_sources  # noqa: E402


def generate(ref_lapack, out):
    return subprocess.run([sys.executable, str(GEN), "--ref-lapack", str(ref_lapack), "--out", str(out)],
                          capture_output=True, text=True)


def snapshot(d):
    return {p.name: p.read_bytes() for p in sorted(d.iterdir())}


@pytest.fixture(scope="module")
def tree(tmp_path_factory, ref_lapack_dir):
    """A generated tree: this generator reads two of its tables."""
    d = tmp_path_factory.mktemp("tree")
    generate_sources.generate(d, ref_lapack_dir)
    return d


def test_deterministic(tree, ref_lapack_dir):
    first = snapshot(tree / OUT)
    r = generate(ref_lapack_dir, tree)
    assert r.returncode == 0, r.stderr
    assert snapshot(tree / OUT) == first, "two runs differ: not deterministic"


@pytest.mark.parametrize(("path", "old", "new", "words"), [
    # The row-major dgemv call with A and X swapped: no known operand swap.
    pytest.param("src/cblas_dgemv.c", "&alpha, A, &F77_lda, X,", "&alpha, X, &F77_lda, A,",
                 ["cblas_dgemv", "unknown pattern"], id="swapped-operands"),
    # A conjugated copy that no longer conjugates.
    pytest.param("src/cblas_zher.c", "x[1] = -xx[1];", "x[1] = xx[1];", ["cblas_zher", "no known pattern"],
                 id="unknown-write"),
])
def test_unknown_shape_fails(tmp_path, tree, ref_lapack_dir, path, old, new, words):
    edited = tmp_path / "lapack"
    shutil.copytree(ref_lapack_dir / "CBLAS", edited / "CBLAS")
    for d in ("BLAS", "INSTALL", "LAPACKE", "SRC"):  # this generator reads only CBLAS
        (edited / d).mkdir()
    src = edited / "CBLAS" / path
    text = src.read_text()
    at = text.rfind(old)  # the last occurrence: the row-major branch
    assert at >= 0, f"'{old}' not found in {path}"
    src.write_text(text[:at] + new + text[at + len(old):])
    r = generate(edited, tree)
    assert r.returncode != 0, f"generation succeeded on an edited {path}"
    for w in words:
        assert w in r.stderr, f"'{w}' missing from the error: {r.stderr.strip()}"
