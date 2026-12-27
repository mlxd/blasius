#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""tools/ci/release_archive.py, the check of its archives in check_release.py, and the jobs of
release.yml that make and attach them. The wheels here are small and made up.

  .venv/bin/python -B -m pytest tools/ci/test_release_archive.py
"""

import hashlib
import re
import sys
import tarfile
import zipfile
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
import check_release as rel  # noqa: E402
import release_archive  # noqa: E402

V = "1.2.3"
PLATFORMS = {"linux-x86_64": "manylinux_2_27_x86_64.manylinux_2_28_x86_64",
             "linux-aarch64": "manylinux_2_28_aarch64",
             "macos-arm64": "macosx_15_0_arm64"}
OWN_LICENCES = ["LICENSE", "NOTICE", *(f"LICENSES/{p.name}" for p in (ROOT / "LICENSES").iterdir())]
SHIM = "INPUT(libblasius.so.1.2)\n"
KEPT = {"bin/blasius": "program", "include/blasius/blasius.h": "header", "lib/libblasius.so": SHIM,
        "lib/libblasius.so.1.2": "library", "lib/blasius/libblasius_openblas_lp64.so": "baseline",
        "lib/blasius/dropin/libblas.so.3": "drop-in", "lib/cmake/BLASius/BLASiusConfig.cmake": "cmake",
        "share/blasius/fortran/blasius.f90": "module"}
PROGRAMS = {"bin/blasius", "lib/libblasius.so.1.2", "lib/blasius/dropin/libblas.so.3"}
PYTHON = ["__init__.py", "_blasius.abi3.so", "_blasius.pyi", "py.typed",
          "lib/libblasius_scipy_lp64.so.1.2", "lib/libblasius_scipy_ilp64.so.1.2"]


def upstream(platform):
    names = ["OpenBLAS-LICENSE", "LAPACK-LICENSE", "GotoBLAS_00License.txt"]
    return [f"lib/blasius/licenses/{n}" for n in names + ["flang-rt-LICENSE.TXT"] * platform.startswith("linux")]


def contents(platform, v):
    """What the archive of `platform` has to hold, below its top folder."""
    return KEPT | {"lib/pkgconfig/blasius.pc": f"prefix=${{pcfiledir}}/../..\nVersion: {v.replace('.dev0', '-dev')}\n"} \
        | {n: f"text of {n}" for n in OWN_LICENCES + upstream(platform)}


def write_wheels(dist, v=V, leave_out=(), extra=(), seconds=0):
    """The wheels and the sdist of a release."""
    dist.mkdir(parents=True)
    (dist / f"blasius-{v}.tar.gz").write_bytes(b"sdist")
    for platform, tag in PLATFORMS.items():
        members = {(f"blasius-{v}.dist-info/licenses/{n}" if n in OWN_LICENCES else f"blasius/{n}"): text
                   for n, text in contents(platform, v).items() if n not in leave_out}
        members |= {f"blasius/{n}": "python" for n in PYTHON} | {f"blasius-{v}.dist-info/METADATA": "Name: blasius"}
        members |= dict.fromkeys(extra, "extra")
        for python in ("cp312-abi3", "cp314-cp314t"):
            with zipfile.ZipFile(dist / f"blasius-{v}-{python}-{tag}.whl", "w") as z:
                z.mkdir("blasius")
                for name, text in members.items():
                    info = zipfile.ZipInfo(name, (2026, 1, 2, 3, 4, seconds))
                    info.external_attr = (0o100755 if name.removeprefix("blasius/") in PROGRAMS else 0o100664) << 16
                    z.writestr(info, text if python == "cp312-abi3" else "of the free-threaded wheel")


@pytest.fixture
def made(tmp_path):
    """Makes the archives of a release, and returns their folder."""
    def make(v=V, **kwargs):
        n = len(list(tmp_path.iterdir()))
        write_wheels(tmp_path / f"dist{n}", v, **kwargs)
        out = tmp_path / f"archives{n}"
        assert release_archive.main([str(tmp_path / f"dist{n}"), str(out)]) == 0
        return out
    return make


def test_one_archive_for_each_platform(made):
    assert {p.name for p in made().iterdir()} == {f"blasius-{V}-{p}.tar.gz" for p in PLATFORMS} | {"SHA256SUMS"}


@pytest.mark.parametrize("platform", PLATFORMS)
def test_what_is_in_an_archive(made, platform):
    top = f"blasius-{V}-{platform}"
    with tarfile.open(made() / f"{top}.tar.gz") as tar:
        members = tar.getmembers()
        got = {m.name.removeprefix(f"{top}/"): tar.extractfile(m).read().decode() for m in members}
    assert got == contents(platform, V)
    assert all(m.name.startswith(f"{top}/") for m in members)
    assert {m.name.removeprefix(f"{top}/") for m in members if m.mode == 0o755} == PROGRAMS
    assert {m.mode for m in members} == {0o755, 0o644}


def test_the_same_wheel_gives_the_same_archive(made):
    one, two = made(), made()
    for p in one.iterdir():
        assert p.read_bytes() == (two / p.name).read_bytes()
    with tarfile.open(next(one.glob("*.tar.gz"))) as tar:
        members = tar.getmembers()
    assert [m.name for m in members] == sorted(m.name for m in members)
    assert {(m.uid, m.gid, m.uname, m.gname) for m in members} == {(0, 0, "", "")}
    assert len({m.mtime for m in members}) == 1


@pytest.mark.parametrize("name", ["blasius.libs/libgfortran.so.5", "blasius/etc/blasius.toml", "blasius/.dylibs/libx.dylib"])
def test_a_file_that_nobody_decided_on(made, name):
    with pytest.raises(SystemExit, match=re.escape(name)):
        made(extra=[name])


def test_no_wheels(tmp_path):
    with pytest.raises(SystemExit, match="no abi3 wheel"):
        release_archive.main([str(tmp_path), str(tmp_path / "out")])


def test_the_sums(made):
    out = made()
    lines = (out / "SHA256SUMS").read_text().splitlines()
    assert lines == [f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}" for p in sorted(out.glob("*.tar.gz"))]


def test_whole_archives(made):
    assert rel.archive_problems(made(), V) == []


def test_the_command_checks_the_version_in_cmakelists(made, capsys):
    stated = rel.set_version.stated((ROOT / "CMakeLists.txt").read_text())
    assert rel.main(["archives", str(made(stated.pip))]) == 0
    assert rel.main(["archives", str(made("99.0.0"))]) == 1
    assert "missing" in capsys.readouterr().err


@pytest.mark.parametrize("platform", PLATFORMS)
def test_a_missing_archive(made, platform):
    out = made()
    (out / f"blasius-{V}-{platform}.tar.gz").unlink()
    assert any(f"{platform}.tar.gz: missing" in p for p in rel.archive_problems(out, V))


def test_an_archive_of_another_version(made):
    out = made("1.2.2")
    problems = rel.archive_problems(out, V)
    assert sum("missing" in p for p in problems) == 3 and sum("unexpected" in p for p in problems) == 3
    # Under the right name, it is found by what is in it.
    for p in out.glob("*.tar.gz"):
        p.rename(out / p.name.replace("1.2.2", V))
    problems = rel.archive_problems(out, V)
    assert sum("top folder" in p for p in problems) == 3 and sum("has version 1.2.2" in p for p in problems) == 3


@pytest.mark.parametrize("name", [*OWN_LICENCES, *upstream("linux-x86_64")])
def test_an_archive_without_a_licence_file(made, name):
    problems = rel.archive_problems(made(leave_out=[name]), V)
    assert problems and all(p.endswith(f"no licence file {name}") for p in problems)
    # The Flang runtime is in the Linux libraries only.
    assert len(problems) == (2 if "flang" in name else 3)


def test_a_changed_archive(made):
    out = made()
    sums = out / "SHA256SUMS"
    text = sums.read_text()
    sums.write_text(text.replace(text[:64], "0" * 64))
    assert [p for p in rel.archive_problems(out, V) if "SHA256SUMS" in p]
    sums.unlink()
    assert [p for p in rel.archive_problems(out, V) if "SHA256SUMS: missing" in p]


# release.yml

def jobs():
    text = (ROOT / ".github" / "workflows" / "release.yml").read_text()
    parts = re.split(r"^  ([\w-]+):\n", text.partition("\njobs:\n")[2], flags=re.M)
    return dict(zip(parts[1::2], parts[2::2]))


def test_only_a_person_starts_a_release():
    text = (ROOT / ".github" / "workflows" / "release.yml").read_text()
    (on,) = re.findall(r"^on:\n((?:  .*\n)+)", text, re.M)
    assert re.findall(r"^  (\S+):", on, re.M) == ["workflow_dispatch"]
    assert '        default: ""\n' in on  # a rehearsal, unless a version is typed


def test_a_release_is_checked_before_anything_is_built():
    body = jobs()["version"]
    for check in ('check_release.py version "$VERSION"', '"$GITHUB_REF" = refs/heads/main', 'refs/tags/v$VERSION'):
        assert check in body
    # As text inside a script, an input could be a command.
    text = (ROOT / ".github" / "workflows" / "release.yml").read_text()
    used = [line.strip() for line in text.splitlines() if "${{ inputs." in line and not line.startswith("run-name:")]
    assert used == ["VERSION: ${{ inputs.version }}"] * 2


def test_only_the_job_that_publishes_can_write():
    assert [name for name, body in jobs().items() if "contents: write" in body] == ["release"]
    for p in (ROOT / ".github" / "workflows").glob("*.yml"):
        assert p.read_text().count(": write") == (2 if p.name == "release.yml" else 0), p.name


def test_the_release_is_published_last():
    """GitHub locks a published release, so its files are ready first, and it waits for PyPI."""
    parts = jobs()
    assert "    needs: [tests, linux-wheels, macos-wheels]\n" in parts["files"]
    assert "    if: inputs.version != ''\n    needs: files\n" in parts["pypi"]
    assert "    environment:\n      name: pypi\n" in parts["pypi"]
    assert "    if: inputs.version != ''\n    needs: [files, pypi]\n" in parts["release"]
    create = parts["release"].index('gh release create "v$VERSION" archives/* --target "$GITHUB_SHA"')
    assert parts["release"].index("refs/tags/v$VERSION") < create


def test_what_is_published_is_what_was_checked():
    """The two last jobs take the files by the number of an artifact made after the checks, not by a name."""
    parts = jobs()
    files = parts["files"]
    for check in ("check_release.py files dist", "check_release.py archives archives"):
        assert files.index(check) < files.index("upload-artifact@")
    assert re.findall(r"id: (\S+)\n\s+with:\n\s+name: \S+\n\s+path: (\S+)", files) == [("dist", "dist/*"), ("archives", "archives/*")]
    for job, what in (("pypi", "dist"), ("release", "archives")):
        assert parts[job].count("download-artifact@") == 1
        assert f"artifact-ids: ${{{{ needs.files.outputs.{what} }}}}\n" in parts[job]
        assert f"      {what}: ${{{{ steps.{what}.outputs.artifact-id }}}}\n" in files
