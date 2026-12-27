#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Checks of a release, for .github/workflows/release.yml (docs/RELEASING.md).

  check_release.py notes         prints the section of this version in CHANGELOG.md, the text of its
                                 GitHub release; fails when there is none, or one without entries
  check_release.py version 0.1.0 the version asked for is the one in CMakeLists.txt, that is no
                                 development version, and CHANGELOG.md has its section
  check_release.py files dist    the folder has the sdist and the six wheels of that version, and
                                 nothing else: an upload to PyPI can't be replaced
  check_release.py archives dir  the folder has the archive of each platform for that version, each
                                 with its licence files, and their sums (tools/ci/release_archive.py)

Standard library only.
"""

from __future__ import annotations

import argparse
import re
import sys
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools" / "ci")]
import release_archive  # noqa: E402
import set_version  # noqa: E402

PYTHONS = ("cp312-abi3", "cp314-cp314t")
# auditwheel may put an older name of the same policy, or more than one, before manylinux_2_28.
PLATFORMS = (r"(?:manylinux\w+\.)*manylinux_2_28_x86_64(?:\.manylinux\w+)*",
             r"(?:manylinux\w+\.)*manylinux_2_28_aarch64(?:\.manylinux\w+)*",
             r"macosx_15_0_arm64")
# The notices of the OpenBLAS in an archive. The Fortran runtime is in the Linux ones only.
UPSTREAM = ("OpenBLAS-LICENSE", "LAPACK-LICENSE", "GotoBLAS_00License.txt")
UPSTREAM_LINUX = ("flang-rt-LICENSE.TXT",)


def version_problems(asked: str, v: str) -> list[str]:
    if v.endswith("-dev"):
        return [f"{v} is a development version: run tools/set_version.py {v.removesuffix('-dev')} and merge that first"]
    return [] if asked == v else [f"asked to release {asked}, but CMakeLists.txt has version {v}"]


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


def contents_problems(archive: Path, platform: str, version: set_version.Version) -> list[str]:
    """What is wrong inside one archive: its top folder, its version and its licence files."""
    expected, problems = archive.name.removesuffix(".tar.gz"), []
    with tarfile.open(archive) as tar:
        sizes = {m.name: m.size for m in tar if m.isfile()}
        tops = sorted({n.partition("/")[0] for n in sizes})
        if tops != [expected]:
            problems.append(f"the top folder is {', '.join(tops) or 'missing'}, expected {expected}")
        top = tops[0] if tops else expected
        pc = f"{top}/lib/pkgconfig/blasius.pc"
        stated = re.search(r"^Version: (.+)$", tar.extractfile(pc).read().decode(), re.M) if pc in sizes else None
    if not stated or stated[1] != str(version):
        problems.append(f"lib/pkgconfig/blasius.pc has version {stated[1] if stated else 'none'}, expected {version}")
    licences = ["LICENSE", "NOTICE", *(f"LICENSES/{p.name}" for p in sorted((ROOT / "LICENSES").iterdir())),
                *(f"lib/blasius/licenses/{n}" for n in UPSTREAM + UPSTREAM_LINUX * platform.startswith("linux"))]
    return problems + [f"no licence file {n}" for n in licences if not sizes.get(f"{top}/{n}")]


def archive_problems(folder: Path, v: str) -> list[str]:
    """What is wrong with the archives of a release of version `v`, and with the file of their sums."""
    version = set_version.Version.parse(v)
    want = {release_archive.archive_name(version.pip, p): p for p in release_archive.PLATFORMS}
    there = {p.name for p in folder.iterdir()}
    problems = [f"{n}: missing" for n in [*want, release_archive.SUMS] if n not in there]
    problems += [f"unexpected file: {n}" for n in sorted(there - {*want, release_archive.SUMS})]
    for name in sorted(there & set(want)):
        problems += [f"{name}: {p}" for p in contents_problems(folder / name, want[name], version)]
    if release_archive.SUMS in there:
        archives = [p for p in folder.iterdir() if p.name != release_archive.SUMS]
        if (folder / release_archive.SUMS).read_text() != release_archive.sums(archives):
            problems.append(f"{release_archive.SUMS}: not the sums of these archives")
    return problems


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="what", required=True)
    sub.add_parser("notes")
    sub.add_parser("version").add_argument("version")
    sub.add_parser("files").add_argument("dist", type=Path)
    sub.add_parser("archives").add_argument("dist", type=Path)
    args = ap.parse_args(argv)
    v = str(set_version.stated((ROOT / "CMakeLists.txt").read_text()))
    changelog = (ROOT / "CHANGELOG.md").read_text(encoding="utf-8")
    if args.what == "notes":
        problems = section_problems(changelog, v)
    elif args.what == "version":
        problems = version_problems(args.version, v) or section_problems(changelog, v)
    else:
        names = [p.relative_to(args.dist).as_posix() for p in args.dist.rglob("*") if p.is_file()]
        problems = file_problems(names, v) if args.what == "files" else archive_problems(args.dist, v)
    for p in problems:
        print(f"check_release: {p}", file=sys.stderr)
    if not problems:
        print(section(changelog, v) if args.what == "notes" else f"check_release: {args.what} ok, version {v}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
