#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Checks of a release, for .github/workflows/release.yml (docs/RELEASING.md).

  check_release.py tag v0.1.0    the tag is `v` and the version in CMakeLists.txt, and that is no
                                 development version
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
    sub.add_parser("tag").add_argument("tag")
    sub.add_parser("files").add_argument("dist", type=Path)
    args = ap.parse_args(argv)
    v = str(set_version.stated((ROOT / "CMakeLists.txt").read_text()))
    if args.what == "tag":
        problems = tag_problems(args.tag, v)
    else:
        problems = file_problems([p.relative_to(args.dist).as_posix() for p in args.dist.rglob("*") if p.is_file()], v)
    for p in problems:
        print(f"check_release: {p}", file=sys.stderr)
    if not problems:
        print(f"check_release: {args.what} ok, version {v}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
