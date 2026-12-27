#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""The archives of a release, for C, C++, Rust and Fortran users who have no Python.

  release_archive.py dist archives    one archive for each platform that has a wheel in `dist`, for
                                      example blasius-X.Y.Z-linux-x86_64.tar.gz, and SHA256SUMS

Nothing is built: an archive has the files of a wheel that is already tested, in one top folder, with
BLASius's licence files on top. What only Python uses stays out. A file that is neither on the list of
what goes in nor on the list of what stays out is an error, so a new one needs a decision here.
The same wheel always gives the same archive.

Standard library only.
"""

from __future__ import annotations

import argparse
import calendar
import gzip
import hashlib
import io
import re
import sys
import tarfile
import zipfile
from pathlib import Path

SUMS = "SHA256SUMS"
# An archive's platform, and the wheel tag it comes from.
PLATFORMS = {"linux-x86_64": r"manylinux\w+_x86_64",
             "linux-aarch64": r"manylinux\w+_aarch64",
             "macos-arm64": r"macosx_\d+_\d+_arm64"}
# The package's own modules and extension, and the libraries that blasius.dropin loads for the NumPy
# and SciPy of PyPI. Then what goes in, by its path in the archive.
PYTHON_ONLY = re.compile(r"blasius/([^/]+\.pyi?|py\.typed|_blasius[^/]*\.so|lib/libblasius_scipy_[^/]+)|[^/]+\.dist-info/[^/]+")
KEPT = re.compile(r"blasius/((?:bin|include|lib|share)/.+)|[^/]+\.dist-info/licenses/(.+)")


def archive_name(version: str, platform: str) -> str:
    return f"blasius-{version}-{platform}.tar.gz"


def named_after(wheel: str) -> str:
    """The name of the archive that is made from `wheel`."""
    _, version, _, _, tag = wheel.removesuffix(".whl").split("-")
    for platform, pattern in PLATFORMS.items():
        if re.search(pattern, tag):
            return archive_name(version, platform)
    raise SystemExit(f"release_archive: {wheel}: no archive is planned for this platform")


def repack(wheel: Path, out: Path) -> Path:
    archive = out / named_after(wheel.name)
    top = archive.name.removesuffix(".tar.gz")
    with zipfile.ZipFile(wheel) as z:
        kept, unknown = {}, []
        for info in z.infolist():
            if info.is_dir() or PYTHON_ONLY.fullmatch(info.filename):
                continue
            if m := KEPT.fullmatch(info.filename):
                kept[f"{top}/{m[1] or m[2]}"] = info
            else:
                unknown.append(info.filename)
        if unknown:
            raise SystemExit(f"release_archive: {wheel.name} has files that this script does not know, "
                             f"decide if they go in: {', '.join(unknown)}")
        # One time for every file. Not 1970: a build tool compares it with that of its own output.
        mtime = calendar.timegm(max(info.date_time for info in kept.values()))
        # gzip would write the present time and the file's name into its header.
        with open(archive, "wb") as f, gzip.GzipFile("", "wb", fileobj=f, mtime=0) as gz, \
                tarfile.open(fileobj=gz, mode="w", format=tarfile.USTAR_FORMAT) as tar:
            for name, info in sorted(kept.items()):
                member = tarfile.TarInfo(name)  # owner 0, without a name
                member.size, member.mtime = info.file_size, mtime
                member.mode = 0o755 if info.external_attr >> 16 & 0o100 else 0o644
                tar.addfile(member, io.BytesIO(z.read(info)))
    return archive


def sums(archives: list[Path]) -> str:
    """What `sha256sum` prints for them, which `sha256sum --check` and `shasum --check` read."""
    return "".join(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n" for p in sorted(archives))


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dist", type=Path, help="the folder with the wheels")
    ap.add_argument("out", type=Path, help="where the archives go")
    args = ap.parse_args(argv)
    # Every wheel of a platform has the same libraries: take the one for the regular Pythons.
    wheels = sorted(args.dist.glob("blasius-*-abi3-*.whl"))
    if not wheels:
        raise SystemExit(f"release_archive: no abi3 wheel in {args.dist}")
    args.out.mkdir(parents=True, exist_ok=True)
    archives = [repack(w, args.out) for w in wheels]
    (args.out / SUMS).write_text(sums(archives))
    for a in archives:
        print(f"release_archive: {a} ({a.stat().st_size / 1e6:.0f} MB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
