# SPDX-License-Identifier: Apache-2.0
"""Find the pinned Reference-LAPACK's Fortran sources and its C interfaces (LAPACKE and CBLAS).

The generators and checks that read netlib's sources call resolve().
An explicit directory (their --ref-lapack DIR) wins; CTest passes the tree
CMake fetched (cmake/BlasiusRefLapack.cmake), so a test run downloads nothing.
Otherwise the tarball that ext/ref-lapack.pin names is downloaded once, checked
against the pin's SHA-256, and its BLAS/, CBLAS/, INSTALL/, LAPACKE/, SRC/ and
LICENSE kept in ~/.cache/blasius/ref-lapack/<sha256>-blas-cblas-install-lapacke-src/.
The entry's name says what it keeps, so a copy made for a shorter list is never
taken for a whole one.

Standard library only; Python 3.11.4 or later (tarfile's extraction filters).
"""

from __future__ import annotations

import hashlib
import re
import shutil
import tarfile
import tempfile
import urllib.request
from pathlib import Path, PurePosixPath

PIN = Path(__file__).resolve().parent.parent / "ext" / "ref-lapack.pin"
DIRS = ("BLAS", "CBLAS", "INSTALL", "LAPACKE", "SRC")
KEEP = (*DIRS, "LICENSE")


class RefLapackError(Exception):
    """The Reference-LAPACK sources can't be had, or are not what the pin says."""


def read_pin(path: Path = PIN) -> dict[str, str]:
    """The key=value lines of the pin file."""
    return dict(re.findall(r"^([a-z0-9]+)=(.*)$", path.read_text(), re.M))


def add_argument(parser) -> None:
    """Add --ref-lapack DIR to an argparse parser."""
    parser.add_argument("--ref-lapack", type=Path, default=None, metavar="DIR",
                        help="Reference-LAPACK source tree (default: the one ext/ref-lapack.pin names, "
                             "downloaded once into ~/.cache/blasius/ref-lapack)")


def resolve(explicit: Path | None = None, *, pin: Path = PIN, cache: Path | None = None) -> Path:
    """The directory holding DIRS: `explicit`, else the cache entry of `pin`,
    filled on a miss."""
    if explicit is not None:
        check_tree(explicit, str(explicit))
        return explicit
    pinned = read_pin(pin)
    cache = cache or Path.home() / ".cache" / "blasius" / "ref-lapack"
    entry = cache / entry_name(pinned)
    # An entry only ever appears whole (publish), so its existence is enough.
    if entry.is_dir():
        return entry
    cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".tmp-", dir=cache) as tmp:
        tarball = Path(tmp) / "lapack.tar.gz"
        download(pinned["url"], pinned["sha256"], tarball)
        tree = Path(tmp) / "tree"
        extract(tarball, tree)
        check_tree(tree, pinned["url"])
        publish(tree, entry)
    return entry


def entry_name(pinned: dict[str, str]) -> str:
    """The cache entry of a pin: its hash and the directories kept."""
    return "-".join((pinned["sha256"], *(d.lower() for d in DIRS)))


def check_tree(tree: Path, name: str) -> None:
    missing = [d for d in DIRS if not (tree / d).is_dir()]
    if missing:
        raise RefLapackError(f"{name} has no {' or '.join(f'{d}/' for d in missing)}: "
                             "not a Reference-LAPACK source tree")


def download(url: str, sha256: str, dest: Path) -> None:
    """Download `url` to `dest` and check its SHA-256."""
    with urllib.request.urlopen(url, timeout=120) as response, open(dest, "wb") as f:
        shutil.copyfileobj(response, f)
    with open(dest, "rb") as f:
        got = hashlib.file_digest(f, "sha256").hexdigest()
    if got != sha256:
        raise RefLapackError(f"{url} has SHA-256 {got}, but ext/ref-lapack.pin says {sha256}")


def extract(tarball: Path, dest: Path) -> None:
    """Extract KEEP from `tarball` into `dest`, without the tarball's top-level directory."""
    dest.mkdir()
    with tarfile.open(tarball) as tf:
        for member in tf:
            path = PurePosixPath(member.name)
            # Checked here for every member, kept or not; the "data" filter
            # checks links and permissions of the kept ones too.
            if path.is_absolute() or ".." in path.parts:
                raise RefLapackError(f"unsafe path in the tarball: {member.name}")
            if len(path.parts) < 2 or path.parts[1] not in KEEP:
                continue
            inner = member.replace(name=str(PurePosixPath(*path.parts[1:])))
            try:
                tf.extract(inner, dest, filter="data")
            except tarfile.FilterError as e:
                raise RefLapackError(f"unsafe member in the tarball: {e}") from e


def publish(tree: Path, entry: Path) -> None:
    """Rename `tree` to the cache entry; a concurrent caller's finished entry stands."""
    try:
        tree.rename(entry)
    except OSError:
        if not entry.is_dir():
            raise
