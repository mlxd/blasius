#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Write python/PYPI.md, the project's page on PyPI: README.md with full links.

PyPI shows the page outside the repository, where a relative link or image leads nowhere. After a
change of README.md:

    python3 tools/pypi_readme.py

tools/ci/test_pypi_readme.py fails when the two differ. Standard library only.
"""

from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PAGE = ROOT / "python" / "PYPI.md"
REPOSITORY = "mlxd/blasius"
NOTE = "<!-- Generated from README.md by tools/pypi_readme.py. Do not edit. -->\n\n"

# A Markdown link's target, and the source of an HTML image. Not a full URL, nor a place on the page itself.
RELATIVE = r"(?![a-z][a-z0-9+.-]*:|#|/)"
LINK = re.compile(rf"(?<=\]\(){RELATIVE}(?=[^)\s]+\))")
IMAGE = re.compile(rf"(?<=\bsrc=\"){RELATIVE}|(?<=\bsrcset=\"){RELATIVE}")


def full_links(text: str) -> str:
    text = LINK.sub(f"https://github.com/{REPOSITORY}/blob/main/", text)
    return IMAGE.sub(f"https://raw.githubusercontent.com/{REPOSITORY}/main/", text)


def page() -> str:
    return NOTE + full_links((ROOT / "README.md").read_text(encoding="utf-8"))


if __name__ == "__main__":
    PAGE.write_text(page(), encoding="utf-8")
