#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""The version of BLASius, stated once in CMakeLists.txt, and the files that repeat it.

  set_version.py               print it
  set_version.py 0.3.0-dev     set it, there and in the samples, test projects and pins that name it,
                               and on top of CHANGELOG.md
  set_version.py --check       fail where one of those disagrees with CMakeLists.txt

A version is x.y.z in a release and x.y.z-dev in between: main has the mark from the commit after a
release until the next one (docs/RELEASING.md). pip writes the mark as x.y.z.dev0, which it sorts
before x.y.z. So a pin on BLASius in this repository starts at x.y.0.dev0, which both satisfy.

Standard library only.
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path
from typing import NamedTuple

ROOT = Path(__file__).resolve().parents[1]
STATED = re.compile(r'(project\("blasius"\s+VERSION\s+)([0-9]+\.[0-9]+\.[0-9]+)([\s\S]*?\nset\(BLASIUS_VERSION_MARK ")((?:-dev)?)("\))')
SECTION = re.compile(r"^## (\S+)$", re.M)  # of CHANGELOG.md, the newest version first
# Where a version is history, or another project's.
ELSEWHERE = ("CHANGELOG.md", "docs/findings/", "docs/adr/", "ext/", "LICENSES/", "tools/set_version.py",
             "tools/test_set_version.py", "tools/ci/test_check_release.py")


class Version(NamedTuple):
    major: int
    minor: int
    patch: int
    mark: str = ""

    @classmethod
    def parse(cls, text: str) -> Version:
        m = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)(-dev)?", text)
        if not m:
            raise ValueError(f"{text!r} is no version of BLASius: x.y.z, or x.y.z-dev between releases")
        return cls(int(m[1]), int(m[2]), int(m[3]), m[4] or "")

    def __str__(self) -> str:
        return f"{self.numbers}{self.mark}"

    @property
    def numbers(self) -> str:
        return f"{self.major}.{self.minor}.{self.patch}"

    @property
    def series(self) -> str:
        """The part a Consumer pins and the library's name carries."""
        return f"{self.major}.{self.minor}"

    @property
    def next_series(self) -> str:
        return f"{self.major}.{self.minor + 1}"

    @property
    def pip(self) -> str:
        return self.numbers + (".dev0" if self.mark else "")


def stated(cmake: str) -> Version:
    m = STATED.search(cmake)
    if not m:
        raise SystemExit("set_version: CMakeLists.txt has no project version with BLASIUS_VERSION_MARK after it")
    return Version.parse(m[2] + m[4])


def repeated(v: Version) -> list[tuple[re.Pattern[str], str]]:
    """What a file says about the version, as patterns, and what it has to say for `v`."""
    old, low, high = r"\d+\.\d+", v.series, v.next_series
    return [(re.compile(pattern), new) for pattern, new in (
        (rf"((?:find_package\(|NAMES )BLASius ){old}(?=[ )])", rf"\g<1>{low}"),
        (rf"(SameMinorVersion`: `){old}(` takes any `){old}(\.x` and refuses `){old}", rf"\g<1>{low}\g<2>{low}\g<3>{high}"),
        (rf"(CONSUMER_VERSION \"){old}", rf"\g<1>{low}"),
        # Python pins, on BLASius and on its optional packages, which share its minor version.
        (rf"(\bblasius(?:-jax|-torch)?>=){old}\.0(?:\.dev0)?,<{old}", rf"\g<1>{low}.0.dev0,<{high}"),
        # meson and autotools.
        (rf"(version: \['>=){old}(\.0)?(', '<){old}", rf"\g<1>{low}\g<2>\g<3>{high}"),
        (rf"(dependency\('blasius[\w-]*', version: '>=){old}", rf"\g<1>{low}"),
        (rf"(blasius >= ){old}( blasius < ){old}", rf"\g<1>{low}\g<2>{high}"),
        # The library's file name in a Consumer's repair command.
        (rf"(--exclude libblasius\.so\.){old}", rf"\g<1>{low}"),
        # The release a sample downloads.
        (rf"(\brevision = v){old}\.\d+", rf"\g<1>{v.numbers}"),
        (rf"(\bblasius-){old}\.\d+(?=\.tar\.gz)", rf"\g<1>{v.numbers}"),
    )]


def files(root: Path) -> list[Path]:
    names = subprocess.run(["git", "-C", str(root), "ls-files", "-z"], check=True, capture_output=True, text=True).stdout
    return [root / n for n in names.split("\0") if n and not n.startswith(ELSEWHERE) and (root / n).is_file()]


def updated(text: str, v: Version) -> str:
    for pattern, new in repeated(v):
        text = pattern.sub(new, text)
    return text


def with_section(changelog: str, v: Version) -> str:
    """CHANGELOG.md with the section of `v` on top. That of a development version is renamed, a release keeps its own."""
    top = SECTION.search(changelog)
    if top and top[1] == str(v):
        return changelog
    if top and top[1].endswith("-dev"):
        return f"{changelog[:top.start()]}## {v}{changelog[top.end():]}"
    at = top.start() if top else len(changelog)
    return f"{changelog[:at]}## {v}\n\n{changelog[at:]}"


def main(argv: list[str] | None = None, root: Path = ROOT) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("version", nargs="?")
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)
    cmake = root / "CMakeLists.txt"
    if args.version and args.check:
        ap.error("--check takes no version")
    if not args.version and not args.check:
        print(stated(cmake.read_text()))
        return 0
    if args.version:
        try:
            v = Version.parse(args.version)
        except ValueError as e:
            ap.error(str(e))
        stated(cmake.read_text())
        cmake.write_text(STATED.sub(rf"\g<1>{v.numbers}\g<3>{v.mark}\g<5>", cmake.read_text(), count=1))
    else:
        v = stated(cmake.read_text())
    wrong = 0
    changelog = root / "CHANGELOG.md"
    text = changelog.read_text(encoding="utf-8")
    if args.version:
        changelog.write_text(with_section(text, v), encoding="utf-8")
    elif with_section(text, v) != text:
        wrong += 1
        top = SECTION.search(text)
        print(f"CHANGELOG.md: the top section is {top[0] if top else 'missing'}, expected ## {v}", file=sys.stderr)
    for path in files(root):
        try:
            text = path.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            continue
        new = updated(text, v)
        if new == text:
            continue
        if args.version:
            path.write_text(new, encoding="utf-8")
            print(path.relative_to(root))
            continue
        for number, (a, b) in enumerate(zip(text.splitlines(), new.splitlines()), 1):
            if a != b:
                wrong += 1
                print(f"{path.relative_to(root)}:{number}: {a.strip()}\n    expected: {b.strip()}", file=sys.stderr)
    if wrong:
        print(f"set_version: {wrong} line(s) disagree with CMakeLists.txt; run tools/set_version.py {v}", file=sys.stderr)
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
