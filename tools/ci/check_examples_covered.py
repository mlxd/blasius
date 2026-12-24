#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Check that every file under examples/ is shown on some documentation page.

The docs.examples_covered CTest test (label docs). A page
shows a file with a MyST `literalinclude` (a source, a script, a CMake file)
or `include` (a Markdown file rendered as part of the page) directive whose
path, relative to the page, resolves to it. So a new example can't land
without a page that shows it. The pages are the Markdown files under docs/.

Files under examples/ are the tracked ones (`git ls-files`), or, outside a git
checkout, every file except dot-directories, build trees and __pycache__.

    check_examples_covered.py                       # the docs.examples_covered test
    check_examples_covered.py --extra examples/x.c  # also expect examples/x.c (the planted test)

Standard library only.
"""

import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DIRECTIVE = re.compile(r"^(?:```+|~~~+|:::+)\s*\{(?:literalinclude|include)\}\s+(\S+)", re.M)
SKIP_DIRS = ("build", "install", "__pycache__")


def example_files() -> set[str]:
    try:
        out = subprocess.run(["git", "ls-files", "examples"], cwd=ROOT, check=True,
                             stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True).stdout
        files = set(out.split())
        if files:
            return files
    except (OSError, subprocess.CalledProcessError):
        pass
    return {p.relative_to(ROOT).as_posix() for p in (ROOT / "examples").rglob("*")
            if p.is_file() and not any(part.startswith((".", *SKIP_DIRS))
                                       for part in p.relative_to(ROOT / "examples").parts[:-1])}


def shown_files() -> dict[str, str]:
    """Repository paths a docs page includes, each with the first page that does."""
    shown: dict[str, str] = {}
    for page in sorted((ROOT / "docs").rglob("*.md")):
        for m in DIRECTIVE.finditer(page.read_text()):
            target = (page.parent / m.group(1)).resolve()
            try:
                rel = target.relative_to(ROOT).as_posix()
            except ValueError:
                continue
            shown.setdefault(rel, page.relative_to(ROOT).as_posix())
    return shown


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--extra", action="append", default=[],
                    help="a path under examples/ to expect as well (the planted test)")
    a = ap.parse_args()
    files = example_files() | set(a.extra)
    shown = shown_files()
    missing = sorted(f for f in files if f not in shown)
    for f in missing:
        print(f"{f}: not shown on any docs page; add a literalinclude (or include) of it to a page "
              f"under docs/examples/")
    print(f"{len(files) - len(missing)} of {len(files)} files under examples/ are shown in the docs")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
