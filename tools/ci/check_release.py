#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Checks of a release, for .github/workflows/release.yml (docs/RELEASING.md).

  check_release.py notes         prints the section of this version in CHANGELOG.md, the text of its
                                 GitHub release; fails when there is none, or one without entries
  check_release.py tag v0.1.0    the tag is `v` and the version in CMakeLists.txt, that is no
                                 development version, and CHANGELOG.md has its section
  check_release.py files dist    the folder has the sdist and the six wheels of that version, and
                                 nothing else: an upload to PyPI can't be replaced

Standard library only.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import set_version  # noqa: E402

PYTHONS = ("cp312-abi3", "cp314-cp314t")
# auditwheel may put an older name of the same policy, or more than one, before manylinux_2_28.
PLATFORMS = (r"(?:manylinux\w+\.)*manylinux_2_28_x86_64(?:\.manylinux\w+)*",
             r"(?:manylinux\w+\.)*manylinux_2_28_aarch64(?:\.manylinux\w+)*",
             r"macosx_15_0_arm64")


def tag_problems(tag: str, v: str) -> list[str]:
    if v.endswith("-dev"):
        return [f"{v} is a development version: run tools/set_version.py {v.removesuffix('-dev')} and merge that first"]
    return [] if tag == f"v{v}" else [f"the tag is {tag}, but CMakeLists.txt has version {v}: expected v{v}"]


def section(changelog: str, v: str) -> str | None:
    """What CHANGELOG.md says of version `v`, without the heading; None when it has no such section."""
    m = re.search(rf"^## {re.escape(v)}\n(.*?)(?=^## |\Z)", changelog, re.M | re.S)
    return m[1].strip() if m else None


def section_problems(changelog: str, v: str) -> list[str]:
    text = section(changelog, v)
    if text is None:
        return [f"CHANGELOG.md has no section ## {v}"]
    if not re.sub(r"<!--.*?-->|^#+ [^\n]*$", "", text, flags=re.M | re.S).strip():
        return [f"the section ## {v} of CHANGELOG.md has no entries"]
    return []


def file_problems(names: list[str], v: str) -> list[str]:
    """What is missing from, doubled in or foreign to a release of version `v`."""
    v = set_version.Version.parse(v).pip  # a start by hand builds a development version
    base = re.escape(f"blasius-{v}")
    want = {f"blasius-{v}.tar.gz": f"{base}\\.tar\\.gz"}
    want |= {f"wheel {py} {plat.split(')*')[1] if ')*' in plat else plat}": f"{base}-{py}-{plat}\\.whl"
             for py in PYTHONS for plat in PLATFORMS}
    problems, known = [], set()
    for what, pattern in want.items():
        found = [n for n in names if re.fullmatch(pattern, n)]
        known.update(found)
        if len(found) != 1:
            problems.append(f"{what}: expected one file, found {found or 'none'}")
    return problems + [f"unexpected file: {n}" for n in sorted(set(names) - known)]


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="what", required=True)
    sub.add_parser("notes")
    sub.add_parser("tag").add_argument("tag")
    sub.add_parser("files").add_argument("dist", type=Path)
    args = ap.parse_args(argv)
    v = str(set_version.stated((ROOT / "CMakeLists.txt").read_text()))
    changelog = (ROOT / "CHANGELOG.md").read_text(encoding="utf-8")
    if args.what == "notes":
        problems = section_problems(changelog, v)
    elif args.what == "tag":
        problems = tag_problems(args.tag, v) or section_problems(changelog, v)
    else:
        problems = file_problems([p.relative_to(args.dist).as_posix() for p in args.dist.rglob("*") if p.is_file()], v)
    for p in problems:
        print(f"check_release: {p}", file=sys.stderr)
    if not problems:
        print(section(changelog, v) if args.what == "notes" else f"check_release: {args.what} ok, version {v}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
