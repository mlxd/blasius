#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""BLASIUS_LAPACK_SRC and BLASIUS_OPENBLAS_SRC (docs/BUILDING.md, "Building offline").

Each case configures a small CMake project that includes this checkout's
cmake/BlasiusRefLapack.cmake or cmake/BlasiusOpenblasSource.cmake, with pin files
that name small archives built here. No compiler, no OpenBLAS build, and no
network: a download is of a file:// URL. The last test is of another module that reads the
cache, cmake/BlasiusFortranNames.cmake.

  python -I -B -m pytest tests/source_options/test_source_options.py [--cmake cmake]
"""

import hashlib
import io
import re
import shutil
import subprocess
import tarfile
from dataclasses import dataclass
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]


@dataclass(frozen=True)
class Option:
    name: str
    label: str
    pin: str
    module: str
    dep: str
    dirs: tuple[str, ...]

    @property
    def cmake_override(self) -> str:
        return f"FETCHCONTENT_SOURCE_DIR_{self.dep.upper()}"


OPTIONS = [
    Option("BLASIUS_LAPACK_SRC", "Reference-LAPACK", "ext/ref-lapack.pin", "BlasiusRefLapack.cmake",
           "blasius_ref_lapack", ("LAPACKE", "CBLAS")),
    Option("BLASIUS_OPENBLAS_SRC", "OpenBLAS", "ext/baseline/openblas.pin", "BlasiusOpenblasSource.cmake",
           "blasius_openblas", ("interface", "lapack-netlib")),
]

# What the project does with the option: ext/baseline fetches OpenBLAS itself, in
# a subdirectory, with a declaration of this shape.
CONSUME_OPENBLAS = """
FetchContent_Declare(blasius_openblas URL "@URL@" URL_HASH SHA256=@SHA@
    DOWNLOAD_EXTRACT_TIMESTAMP ON SOURCE_SUBDIR _none)
FetchContent_MakeAvailable(blasius_openblas)
"""


def read_pin(path: Path) -> dict[str, str]:
    return dict(re.findall(r"^([a-z0-9]+)=(.*)$", path.read_text(), re.M))


def make_archive(path: Path, dirs, content: str) -> Path:
    with tarfile.open(path, "w:gz") as tf:
        for d in dirs:
            info = tarfile.TarInfo(f"top-1.2.3/{d}/file.txt")
            info.size = len(content)
            tf.addfile(info, io.BytesIO(content.encode()))
    return path


@dataclass
class Result:
    ok: bool
    text: str  # CMake's output, its line wrapping undone
    source: str


class Project:
    """The CMake project for one option, configured in one build directory."""

    def __init__(self, root: Path, option: Option, cmake: str):
        self.option, self.cmake = option, cmake
        self.src, self.build = root / "project", root / "build"
        self.archive = make_archive(root / "good.tar.gz", option.dirs, "pinned\n")
        self.url = self.archive.as_uri()
        self.sha = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        self.folder = root / "folder"
        for d in option.dirs:
            (self.folder / d).mkdir(parents=True)
            (self.folder / d / "file.txt").write_text("folder\n")
        pin = self.src / option.pin
        pin.parent.mkdir(parents=True)
        pin.write_text(f"version=v1.2.3\nurl={self.url}\nsha256={self.sha}\n")
        shutil.copytree(ROOT / "cmake", self.src / "cmake")
        (self.src / "sub").mkdir()
        (self.src / "sub" / "CMakeLists.txt").write_text(
            (CONSUME_OPENBLAS.replace("@URL@", self.url).replace("@SHA@", self.sha)
             if option.dep == "blasius_openblas" else "")
            + f'message(STATUS "SOURCE=[${{{option.dep}_SOURCE_DIR}}]")\n')
        (self.src / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.24)\nproject(options LANGUAGES NONE)\n"
            f"include(cmake/{option.module})\nadd_subdirectory(sub)\n")

    def configure(self, *args: str, cwd: Path | None = None) -> Result:
        p = subprocess.run([self.cmake, "-S", str(self.src), "-B", str(self.build), *args],
                           capture_output=True, text=True, cwd=cwd)
        out = p.stdout + p.stderr
        m = re.search(r"SOURCE=\[(.*)\]", out)
        return Result(p.returncode == 0, " ".join(out.split()), m.group(1) if m else "")

    def give(self, path) -> str:
        return f"-D{self.option.name}={path}"

    def content(self, source: str) -> str:
        return (Path(source) / self.option.dirs[0] / "file.txt").read_text()


@pytest.fixture(params=OPTIONS, ids=lambda o: o.name)
def project(request, tmp_path) -> Project:
    return Project(tmp_path, request.param, request.config.getoption("--cmake"))


def check_refused(project: Project, result: Result, given: Path) -> None:
    """An error names the option, the path given, what was expected and the URL."""
    assert not result.ok
    for part in (project.option.name, str(given), f"{project.option.label} 1.2.3", project.url,
                 *(f"{d}/" for d in project.option.dirs)):
        assert part in result.text, f"{part!r} is not in the message:\n{result.text}"


def test_archive_is_accepted_and_unpacked_once(project):
    first = project.configure(project.give(project.archive))
    assert first.ok, first.text
    assert Path(first.source).is_relative_to(project.build)
    assert project.content(first.source) == "pinned\n"
    assert "Unpacking" in first.text and "Downloading" not in first.text
    again = project.configure()
    assert again.ok and again.source == first.source
    assert "Unpacking" not in again.text


def test_folder_is_accepted(project):
    r = project.configure(project.give(project.folder))
    assert r.ok, r.text
    assert Path(r.source) == project.folder
    assert "Downloading" not in r.text


@pytest.mark.parametrize("what", ["folder", "good.tar.gz"])
def test_relative_path_is_relative_to_where_cmake_runs(project, what):
    r = project.configure(project.give(what), cwd=project.archive.parent)
    assert r.ok, r.text


def test_wrong_hash_is_refused(project):
    bad = make_archive(project.archive.parent / "bad.tar.gz", project.option.dirs, "other\n")
    r = project.configure(project.give(bad))
    check_refused(project, r, bad)
    assert "SHA-256" in r.text and project.sha in r.text


def test_missing_path_is_refused(project):
    missing = project.archive.parent / "missing.tar.gz"
    check_refused(project, project.configure(project.give(missing)), missing)


def test_wrong_folder_is_refused(project):
    shutil.rmtree(project.folder / project.option.dirs[1])
    r = project.configure(project.give(project.folder))
    check_refused(project, r, project.folder)
    assert f"no {project.option.dirs[1]}/" in r.text


def test_download_says_how_to_avoid_it(project):
    first = project.configure()
    assert first.ok, first.text
    assert (f"Downloading {project.option.label} 1.2.3 (offline? pass "
            f"-D{project.option.name}=<folder or .tar.gz>)") in first.text
    assert "Downloading" not in project.configure().text, "said again with the sources in place"


def test_clearing_the_option_goes_back_to_downloading(project):
    assert project.configure(project.give(project.folder)).ok
    r = project.configure(project.give(""))
    assert r.ok, r.text
    assert Path(r.source) != project.folder
    assert project.content(r.source) == "pinned\n"


def test_cmakes_own_override_still_works(project):
    r = project.configure(f"-D{project.option.cmake_override}={project.folder}")
    assert r.ok, r.text
    assert Path(r.source) == project.folder
    assert "Downloading" not in r.text


def test_the_option_wins_over_cmakes_own_override(project):
    r = project.configure(f"-D{project.option.cmake_override}={project.folder}", project.give(project.archive))
    assert r.ok, r.text
    assert project.content(r.source) == "pinned\n"


@pytest.mark.parametrize("option", OPTIONS, ids=lambda o: o.name)
def test_the_docs_download_what_the_pin_names(option):
    """The "Building offline" commands in docs/BUILDING.md use the pins' URLs."""
    text = (ROOT / "docs" / "BUILDING.md").read_text()
    section = text.split("## Building offline", 1)[1].split("\n#", 1)[0]
    downloads = dict(re.findall(r"^curl -L -o (\S+) (\S+)$", section, re.M))
    given = re.search(rf"-D{option.name}=(\S+)", section)
    assert given, f"the commands do not pass -D{option.name}"
    assert downloads[given.group(1)] == read_pin(ROOT / option.pin)["url"]
    assert len(downloads) == len(OPTIONS)


@pytest.mark.parametrize(("args", "names"), [
    ((), "on"),
    (("-DBLASIUS_HAVE_FORTRAN_NAMES:INTERNAL=",), "on"),
    (("-DBLASIUS_HAVE_FORTRAN_NAMES=OFF",), "off"),
], ids=["new-folder", "old-folder", "override"])
def test_the_fortran_names_of_a_build_folder(request, tmp_path, args, names):
    """An older BLASius left an empty value in the cache on a processor that had no Fortran names.
    A reconfigure turns them on there, and the tests can still turn them off."""
    (tmp_path / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.24)\nproject(names LANGUAGES NONE)\n"
        f"include({ROOT.as_posix()}/cmake/BlasiusFortranNames.cmake)\n"
        "if(BLASIUS_HAVE_FORTRAN_NAMES)\n    message(STATUS NAMES=on)\nelse()\n    message(STATUS NAMES=off)\nendif()\n")
    for _again in range(2):
        p = subprocess.run([request.config.getoption("--cmake"), "-S", str(tmp_path), "-B", str(tmp_path / "build"), *args],
                           capture_output=True, text=True)
        assert p.returncode == 0, p.stderr
        assert f"NAMES={names}\n" in p.stdout
        args = ()
