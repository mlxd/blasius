#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Find references in the tree that its reader cannot follow.

The tree must stand on its own: it says what a change does and why, and does
not send the reader to an issue number. This script finds what breaks that
rule, line by line, as a lint test or on chosen paths.

A line is reported when it holds either of

  - a bare issue number, `#` and digits, not preceded by a word character,
    `/` or `&` (so `project#12` upstream refs, URL fragments and HTML
    entities are not reports);
  - a match of a pattern in WORDS_FILE, a checkout's own list of words to keep
    out: one regular expression per line, `#` starting a comment line. Without
    that file only the first rule applies.

It is not a report when

  - the number follows `Test ` or `Error ` (CTest's `Test #N`, a runtime's
    `Error #N`);
  - the file is CSS or SVG and the number is a hex colour (3, 4, 6 or 8
    digits);
  - the line carries the marker `private-refs: allow`, for a line that must
    spell a match (this script's own patterns, for example).

There is no file-level allow list. Only the paths in EXCLUDED are skipped.

    check_private_refs.py              # every tracked file
    check_private_refs.py PATH...      # these files, or the tracked files
                                       # under these directories

Each report is `path:line:col: match`, sorted. Exit status is 1 when anything
is reported, 0 when the paths are clean, and 2 when an argument matches no
tracked file or the word list is missing where it belongs. Run it with /usr/bin/python3 (3.11 or later).
"""

import re
import subprocess
import sys
from collections.abc import Sequence
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

# Paths never scanned: an entry ending in `/` is a directory, any other entry
# a single file. A public checkout has none of them.
EXCLUDED = (
    "AGENTS.md",
    "agents/",
    "docs/research/",
    "docs/research.md",
)

MARKER = "private-refs: allow"

WORDS_FILE = "agents/private-words.txt"
# Lookbehinds: not after a word character (upstream `project#12`), `/` (a URL
# fragment) or `&` (an HTML entity such as `&#38;`), nor after CTest's `Test `
# or a runtime's `Error `. The lookahead keeps `#12ab` and `#3-usage` out.
BARE_NUMBER = re.compile(r"(?<![\w/&])(?<!Test )(?<!Error )#\d+(?![\w-])")
HEX_COLOUR_LENGTHS = {3, 4, 6, 8}
HEX_COLOUR_SUFFIXES = (".css", ".svg")


def load_words(root: Path) -> list[re.Pattern[str]]:
    """The patterns of WORDS_FILE; none in a checkout that does not have it.

    Raises ValueError when the file is missing beside AGENTS.md: the two go
    together, and a check that lost its list would pass on anything.
    """
    try:
        text = (root / WORDS_FILE).read_text(encoding="utf-8")
    except FileNotFoundError:
        if (root / "AGENTS.md").exists():
            raise ValueError(f"{WORDS_FILE} is missing") from None
        return []
    return [re.compile(line) for line in text.splitlines() if line and not line.startswith("#")]


def scan_line(line: str, path: str = "", words: Sequence[re.Pattern[str]] = ()) -> list[tuple[int, str]]:
    """The (1-based column, matched text) of each report in one line of `path`."""
    if MARKER in line:
        return []
    hits = []
    for pattern in words:
        hits += [(m.start() + 1, m.group()) for m in pattern.finditer(line)]
    colour_file = path.endswith(HEX_COLOUR_SUFFIXES)
    for m in BARE_NUMBER.finditer(line):
        if colour_file and len(m.group()) - 1 in HEX_COLOUR_LENGTHS:
            continue
        hits.append((m.start() + 1, m.group()))
    return sorted(hits)


def scan_file(root: Path, rel: str,
              words: Sequence[re.Pattern[str]] = ()) -> list[tuple[str, int, int, str]]:
    """Every report in one file as (path, line, column, match); none for binaries."""
    try:
        text = (root / rel).read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError):
        return []  # a binary, or tracked but deleted from the worktree
    return [(rel, n, col, match)
            for n, line in enumerate(text.splitlines(), 1)
            for col, match in scan_line(line, rel, words)]


def excluded(rel: str) -> bool:
    return any(rel == e or (e.endswith("/") and rel.startswith(e)) for e in EXCLUDED)


def tracked_files(root: Path, paths: list[str]) -> list[str]:
    """The tracked files under `paths` (all of them when empty), minus EXCLUDED.

    Raises ValueError naming any path that matches no tracked file, so a typo
    cannot pass as clean.
    """
    def ls_files(*pathspec: str) -> list[str]:
        run = subprocess.run(["git", "ls-files", "-z", "--", *pathspec], cwd=root,
                             capture_output=True)
        if run.returncode:  # e.g. a path outside the repository
            return []
        return [f for f in run.stdout.decode().split("\0") if f]

    if not paths:
        files = ls_files()
    else:
        files = []
        for p in paths:
            found = ls_files(str(Path(p).resolve()))
            if not found:
                raise ValueError(f"no tracked file matches {p}")
            files += found
    return sorted({f for f in files if not excluded(f)})


def main(argv: list[str]) -> int:
    try:
        files = tracked_files(ROOT, argv)
        words = load_words(ROOT)
    except ValueError as exc:
        print(f"check_private_refs: {exc}", file=sys.stderr)
        return 2
    hits = sorted(h for f in files for h in scan_file(ROOT, f, words))
    for path, line, col, match in hits:
        print(f"{path}:{line}:{col}: {match}")
    if hits:
        print(f"check_private_refs: {len(hits)} reference(s) in "
              f"{len({h[0] for h in hits})} file(s)", file=sys.stderr)
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
