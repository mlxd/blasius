# SPDX-License-Identifier: Apache-2.0
"""python/PYPI.md is README.md with full links, and each link into the repository leads to a file."""

from __future__ import annotations

import re
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import pypi_readme  # noqa: E402

BLOB = "https://github.com/mlxd/blasius/blob/main/"
RAW = "https://raw.githubusercontent.com/mlxd/blasius/main/"


@pytest.mark.parametrize("text, want", [
    ("[a](docs/A.md)", f"[a]({BLOB}docs/A.md)"),
    ("[a](docs/A.md#part)", f"[a]({BLOB}docs/A.md#part)"),
    ("[a](https://example.org/x)", "[a](https://example.org/x)"),
    ("[a](mailto:x)", "[a](mailto:x)"),
    ("[a](#part)", "[a](#part)"),
    ('<img src="docs/x.svg" alt="x">', f'<img src="{RAW}docs/x.svg" alt="x">'),
    ('<source srcset="docs/x.svg">', f'<source srcset="{RAW}docs/x.svg">'),
    ('<img src="https://example.org/x.svg">', '<img src="https://example.org/x.svg">'),
    ("f(x) [1] (y)", "f(x) [1] (y)"),
])
def test_full_links(text: str, want: str) -> None:
    assert pypi_readme.full_links(text) == want


def test_readme() -> None:
    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    page = pypi_readme.full_links(readme)
    assert page.replace(BLOB, "").replace(RAW, "") == readme, "only links may change"
    targets = re.findall(r"\]\(([^)\s]+)\)|\bsrc(?:set)?=\"([^\"]+)\"", page)
    links = [a or b for a, b in targets]
    assert links and all(re.match(r"https?://|#", link) for link in links), links
    ours = [link for link in links if link.startswith((BLOB, RAW))]
    assert ours
    for link in ours:
        path = link.removeprefix(BLOB).removeprefix(RAW).split("#")[0]
        assert (ROOT / path).is_file(), f"README.md links to {path}, which does not exist"


def test_page_is_current() -> None:
    assert pypi_readme.PAGE.read_text(encoding="utf-8") == pypi_readme.page(), "run: python3 tools/pypi_readme.py"
