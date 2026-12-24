#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Unit tests for tools/ref_lapack.py, on a tarball built here and read through
a file:// URL: no network, and the cache is a directory under pytest's tmp_path.

  .venv/bin/python -B -m pytest tools/ci/test_ref_lapack.py
"""

import hashlib
import io
import sys
import tarfile
import threading
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import ref_lapack  # noqa: E402

TOP = "lapack-0.0.0"
WANTED = {
    "LICENSE": "licence\n",
    "LAPACKE/LICENSE": "lapacke licence\n",
    "LAPACKE/include/lapacke.h": "/* lapacke.h */\n",
    "CBLAS/include/cblas.h": "/* cblas.h */\n",
    "BLAS/SRC/dgemm.f": "      END\n",
    "SRC/dgetrf.f": "      END\n",
    "INSTALL/dlamch.f": "      END\n",
}
UNWANTED = {
    "README.md": "readme\n",
    "TESTING/dtest.in": "data\n",
    "LICENSES.txt": "not LICENSE\n",
    "CBLAS2/x.c": "int x;\n",
    "TESTING/LAPACKE/x.c": "int y;\n",
}


def make_tarball(path: Path, files: dict[str, str]) -> Path:
    """A .tar.gz of `files` (member name to text)."""
    with tarfile.open(path, "w:gz") as tf:
        for name, text in files.items():
            info = tarfile.TarInfo(name)
            info.size = len(text)
            tf.addfile(info, io.BytesIO(text.encode()))
    return path


def write_pin(path: Path, tarball: Path, sha: str | None = None) -> Path:
    sha = sha or hashlib.sha256(tarball.read_bytes()).hexdigest()
    path.write_text(f"# a comment\nversion=v0.0.0\nurl={tarball.as_uri()}\nsha256={sha}\n")
    return path


def files_under(root: Path) -> set[str]:
    return {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()}


@pytest.fixture
def tarball(tmp_path: Path) -> Path:
    files = {f"{TOP}/{n}": t for n, t in (WANTED | UNWANTED).items()}
    return make_tarball(tmp_path / "v0.0.0.tar.gz", files)


@pytest.fixture
def pin(tmp_path: Path, tarball: Path) -> Path:
    return write_pin(tmp_path / "ref-lapack.pin", tarball)


@pytest.fixture
def cache(tmp_path: Path) -> Path:
    return tmp_path / "cache"


@pytest.fixture
def no_download(monkeypatch):
    def refuse(*_args, **_kwargs):
        pytest.fail("tried to download")
    monkeypatch.setattr(ref_lapack.urllib.request, "urlopen", refuse)


def test_committed_pin_is_complete():
    pin = ref_lapack.read_pin()
    assert set(pin) == {"version", "url", "sha256"}
    assert pin["url"].endswith(f"/{pin['version']}.tar.gz")
    assert len(pin["sha256"]) == 64


def test_explicit_directory_wins(tmp_path, pin, cache, no_download):
    given = tmp_path / "given"
    for d in ref_lapack.DIRS:
        (given / d).mkdir(parents=True)
    assert ref_lapack.resolve(given, pin=pin, cache=cache) == given
    assert not cache.exists()


@pytest.mark.parametrize("missing", ref_lapack.DIRS)
def test_incomplete_explicit_directory_is_an_error(tmp_path, pin, cache, no_download, missing):
    given = tmp_path / "given"
    given.mkdir()
    for d in set(ref_lapack.DIRS) - {missing}:
        (given / d).mkdir()
    with pytest.raises(ref_lapack.RefLapackError, match=f"no {missing}/"):
        ref_lapack.resolve(given, pin=pin, cache=cache)


def test_miss_extracts_only_what_is_kept(pin, cache):
    got = ref_lapack.resolve(pin=pin, cache=cache)
    assert got == cache / ref_lapack.entry_name(ref_lapack.read_pin(pin))
    assert {n: (got / n).read_text() for n in files_under(got)} == WANTED
    assert [p.name for p in cache.iterdir()] == [got.name], "a temporary was left beside the entry"


def test_hit_downloads_nothing(pin, cache, request):
    first = ref_lapack.resolve(pin=pin, cache=cache)
    request.getfixturevalue("no_download")
    assert ref_lapack.resolve(pin=pin, cache=cache) == first


def test_an_entry_made_for_fewer_directories_is_not_used(pin, cache):
    # What an earlier list of directories left behind: named by the hash alone, without BLAS/.
    old = cache / ref_lapack.read_pin(pin)["sha256"]
    for d in ("LAPACKE", "CBLAS"):
        (old / d).mkdir(parents=True)
    got = ref_lapack.resolve(pin=pin, cache=cache)
    assert got != old
    assert (got / "BLAS/SRC/dgemm.f").is_file()


def test_hash_mismatch_raises_and_leaves_no_entry(tmp_path, tarball, cache):
    pin = write_pin(tmp_path / "wrong.pin", tarball, sha="0" * 64)
    with pytest.raises(ref_lapack.RefLapackError, match="SHA-256"):
        ref_lapack.resolve(pin=pin, cache=cache)
    assert list(cache.iterdir()) == []


@pytest.mark.parametrize("name", [
    f"{TOP}/../evil",
    f"{TOP}/LAPACKE/../../evil",
    f"{TOP}/LAPACKE/../../../../evil",
    "/evil",
])
def test_escaping_member_is_rejected(tmp_path, cache, name):
    files = {f"{TOP}/{n}": t for n, t in WANTED.items()} | {name: "evil\n"}
    pin = write_pin(tmp_path / "evil.pin", make_tarball(tmp_path / "evil.tar.gz", files))
    with pytest.raises(ref_lapack.RefLapackError, match="evil"):
        ref_lapack.resolve(pin=pin, cache=cache)
    assert list(cache.iterdir()) == []
    assert not list(tmp_path.rglob("evil"))


def test_escaping_symlink_is_rejected(tmp_path, cache):
    path = make_tarball(tmp_path / "link.tar.gz", {f"{TOP}/{n}": t for n, t in WANTED.items()})
    with tarfile.open(path, "w:gz") as tf:
        info = tarfile.TarInfo(f"{TOP}/LAPACKE/link")
        info.type = tarfile.SYMTYPE
        info.linkname = "../../../outside"
        tf.addfile(info)
    with pytest.raises(ref_lapack.RefLapackError, match="link"):
        ref_lapack.resolve(pin=write_pin(tmp_path / "link.pin", path), cache=cache)
    assert list(cache.iterdir()) == []


def test_tarball_without_the_c_interfaces_is_rejected(tmp_path, cache):
    path = make_tarball(tmp_path / "bare.tar.gz", {f"{TOP}/LICENSE": "x\n", f"{TOP}/CBLAS/a.c": "int a;\n"})
    with pytest.raises(ref_lapack.RefLapackError, match="LAPACKE"):
        ref_lapack.resolve(pin=write_pin(tmp_path / "bare.pin", path), cache=cache)
    assert list(cache.iterdir()) == []


def test_concurrent_resolves_leave_one_valid_entry(pin, cache, monkeypatch):
    # Both callers hold an extracted copy before either renames it into place.
    barrier = threading.Barrier(2, timeout=30)
    publish = ref_lapack.publish

    def together(tmp, entry):
        barrier.wait()
        return publish(tmp, entry)

    monkeypatch.setattr(ref_lapack, "publish", together)
    results, errors = [], []

    def resolve():
        try:
            results.append(ref_lapack.resolve(pin=pin, cache=cache))
        except BaseException as e:  # noqa: BLE001 - reported by the assert below
            errors.append(e)

    threads = [threading.Thread(target=resolve) for _ in range(2)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert not errors
    assert results[0] == results[1]
    assert [p.name for p in cache.iterdir()] == [results[0].name]
    assert files_under(results[0]) == set(WANTED)
