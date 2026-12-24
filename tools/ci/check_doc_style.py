#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Check that BLASius's own C/C++ files use the one documentation style.

The style (docs/DEVELOPMENT.md, "Documentation comments") is
Doxygen with Javadoc-style blocks: `/** ... */` before a declaration and
`/**< ... */` after a member. This check fails a first-party C/C++ file that

  - holds a `///`, `//!` or `/*!` comment (which covers `///<` and `//!<`),
  - spells a Doxygen command with a backslash (`\\brief`) instead of `@`, or
  - has no `@file` block right after its SPDX line, or
  - keeps an old `@author`, `@version`, `@date` or `@copyright` tag (copyright
    lives in REUSE.toml, authorship in git history).

First-party means every tracked C/C++ file except the third-party files of
REUSE.toml (the annotations that do not name "The BLASius contributors") and
the frozen research evidence under docs/research/, whose bytes stay as they are.
ALLOW_LIST holds directories not yet converted; it is empty.

    check_doc_style.py                 # the docs.style CTest test
    check_doc_style.py FILE...         # check these files only, allow-list ignored

Run it with /usr/bin/python3 (3.11 or later, for tomllib).
"""

import fnmatch
import re
import subprocess
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".inc"}

# Frozen research prototypes: BLASius's own, but kept byte for byte (REUSE.toml
# licenses them as evidence, alongside the logs and results).
FROZEN = ("docs/research/**",)

# Directories still in the old style: none, and it stays empty (a directory
# that cannot be converted yet is listed here, with the reason).
ALLOW_LIST: tuple[str, ...] = ()

# `///`, `//!` and `/*!` anywhere in a line, outside a string literal is not
# told apart: first-party code has no reason to spell them in a string.
BAD_COMMENT = re.compile(r"///|//!|/\*!")
OLD_TAG = re.compile(r"[@\\](author|version|date|copyright)\b")
BACKSLASH_CMD = re.compile(r"\\(brief|param|tparam|return|retval|file|details|note|warning|see|code|endcode|pre|post|throws)\b")
# Split so that `reuse lint` does not read this line as a tag.
SPDX = re.compile(r"SPDX-" r"License-Identifier:")
FILE_TAG = re.compile(r"^\s*\*?\s*@file\b")


def third_party_patterns() -> list[str]:
    """Paths REUSE.toml annotates as someone else's: no BLASius copyright."""
    data = tomllib.loads((ROOT / "REUSE.toml").read_text())
    out = []
    for ann in data.get("annotations", []):
        holders = ann.get("SPDX-FileCopyrightText", [])
        holders = [holders] if isinstance(holders, str) else holders
        if any("The BLASius contributors" in h for h in holders):
            continue
        paths = ann["path"]
        out.extend([paths] if isinstance(paths, str) else paths)
    return out


def matches(rel: str, patterns) -> bool:
    # fnmatch's `*` already crosses `/`, so REUSE's `**` is `*` here.
    return any(fnmatch.fnmatchcase(rel, p.replace("**", "*")) for p in patterns)


def first_party_files() -> list[str]:
    out = subprocess.run(["git", "ls-files", "-z"], cwd=ROOT, check=True,
                         capture_output=True).stdout.decode()
    skip = third_party_patterns() + list(FROZEN)
    return sorted(f for f in out.split("\0")
                  if f and Path(f).suffix in SUFFIXES and not matches(f, skip))


def allowed(rel: str) -> bool:
    return any(rel == a or (a.endswith("/") and rel.startswith(a)) for a in ALLOW_LIST)


def header_problem(lines: list[str]) -> str | None:
    """None when an `@file` block follows the SPDX line, else what is wrong."""
    spdx = next((i for i, ln in enumerate(lines[:5]) if SPDX.search(ln)), None)
    if spdx is None:
        return "no SPDX-License-Identifier line in the first 5 lines"
    # The SPDX line ends its own comment; the next non-blank line opens the
    # file block, which must name @file before it closes.
    i = spdx + 1
    while i < len(lines) and not lines[i].strip():
        i += 1
    if i >= len(lines) or not lines[i].lstrip().startswith("/**"):
        return "the line after the SPDX line does not open a /** @file block"
    while i < len(lines):
        if FILE_TAG.search(lines[i].replace("/**", "", 1)):
            return None
        if "*/" in lines[i]:
            break
        i += 1
    return "the block after the SPDX line has no @file"


def check(path: Path, rel: str) -> list[str]:
    try:
        text = path.read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError) as exc:
        return [f"{rel}: cannot read: {exc}"]
    lines = text.splitlines()
    problems = []
    for n, line in enumerate(lines, 1):
        if BAD_COMMENT.search(line):
            problems.append(f"{rel}:{n}: use /** */ or /**< */, not ///, //! or /*!: {line.strip()}")
        if BACKSLASH_CMD.search(line):
            problems.append(f"{rel}:{n}: spell Doxygen commands with @, not \\: {line.strip()}")
        if OLD_TAG.search(line):
            problems.append(f"{rel}:{n}: drop the old @author/@version/@date/@copyright tag")
    msg = header_problem(lines)
    if msg:
        problems.append(f"{rel}:1: {msg}")
    return problems


def main(argv: list[str]) -> int:
    if argv:
        targets = [(Path(a).resolve(), a) for a in argv]
    else:
        targets = [(ROOT / f, f) for f in first_party_files() if not allowed(f)]
    problems = [p for path, rel in targets for p in check(path, rel)]
    for p in problems:
        print(f"check_doc_style: {p}", file=sys.stderr)
    if problems:
        print(f"check_doc_style: {len(problems)} problem(s); the style is in "
              "docs/DEVELOPMENT.md#documentation-comments", file=sys.stderr)
        return 1
    print(f"check_doc_style: {len(targets)} file(s) in the Javadoc style"
          + (f"; not yet converted: {', '.join(ALLOW_LIST)}" if ALLOW_LIST and not argv else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
