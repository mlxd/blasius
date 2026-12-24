#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Fail if an ELF file needs a glibc symbol version above a floor.

The wheel baseline is built against a manylinux_2_28 sysroot,
so every ELF file it produces must see glibc 2.28 headers and libraries. A build
that picks up the host's headers instead binds symbols to newer versions
(pthread_create@GLIBC_2.34), and the wheel would then fail auditwheel late, or
load on too few systems. This is the fast check of the stage: it reads each
file's dynamic symbols and lists every one bound above the floor.

    check_glibc_floor.py [--floor 2.28] [--readelf readelf] <file-or-directory>...

Directories are searched recursively for ELF files. Exit status 1 when a file
needs a version above the floor, 2 when nothing could be checked. Standard
library only; runs readelf (binutils), which reads files of any architecture.
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

GLIBC = re.compile(r"GLIBC_(\d+(?:\.\d+)*)$")


def version_tuple(text: str) -> tuple[int, ...]:
    return tuple(int(p) for p in text.split("."))


def is_elf(path: Path) -> bool:
    try:
        with open(path, "rb") as f:
            return f.read(4) == b"\x7fELF"
    except OSError:
        return False


def elf_files(args: list[str]) -> list[Path]:
    found = []
    for a in args:
        p = Path(a)
        for f in sorted(p.rglob("*") if p.is_dir() else [p]):
            if f.is_file() and not f.is_symlink() and is_elf(f):
                found.append(f)
    return found


def too_new(readelf: str, path: Path, floor: tuple[int, ...]) -> list[str]:
    """The `symbol@GLIBC_x.y` entries of path's dynamic symbols above the floor."""
    out = subprocess.run([readelf, "--wide", "--dyn-syms", str(path)],
                         capture_output=True, text=True, check=True).stdout
    bad = []
    for line in out.splitlines():
        # ... UND pthread_create@GLIBC_2.34 (2)
        m = re.search(r"\s(\S+)@(GLIBC_\S+)(?:\s|$)", line)
        if not m:
            continue
        v = GLIBC.match(m.group(2))
        if v and version_tuple(v.group(1)) > floor:
            bad.append(f"{m.group(1)}@{m.group(2)}")
    return sorted(set(bad))


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("--floor", default="2.28", help="highest GLIBC_x.y allowed (default 2.28)")
    p.add_argument("--readelf", default="readelf")
    p.add_argument("paths", nargs="+")
    a = p.parse_args()
    floor = version_tuple(a.floor)
    files = elf_files(a.paths)
    if not files:
        print(f"check_glibc_floor: no ELF files under {a.paths}", file=sys.stderr)
        return 2
    failed = False
    for f in files:
        bad = too_new(a.readelf, f, floor)
        if bad:
            failed = True
            print(f"FAIL {f}: needs glibc above {a.floor}: {', '.join(bad)}", file=sys.stderr)
        else:
            print(f"ok   {f}: no symbol above GLIBC_{a.floor}")
    if failed:
        print("check_glibc_floor: the baseline saw host glibc headers or libraries; it must be built "
              "against the manylinux_2_28 sysroot (--sysroot).", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
