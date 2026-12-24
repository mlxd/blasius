# SPDX-License-Identifier: Apache-2.0
"""Which configuration file a program gets, and that no other one is looked for.

    by default      <directory of libblasius>/../etc/blasius/blasius.toml
    at configure    <directory>/blasius.toml with -DBLASIUS_CONFIG_DIR=<directory>, a second build
    at run time     the file of BLASIUS_CONFIG or blasius_set_config_file

Each file sets `threads` to another number, so the number says which was read.
"""

import os
import re
import shutil
import subprocess
from pathlib import Path

import pytest


def run(cmd, **kw) -> str:
    p = subprocess.run([str(c) for c in cmd], text=True, capture_output=True, **kw)
    assert p.returncode == 0, f"{cmd}\n{p.stdout}{p.stderr}"
    return p.stdout + p.stderr


def write(path: Path, threads: int) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(f"threads = {threads}\n")
    return path


class Installed:
    """One installed BLASius, and the program run against it with nothing configured."""

    def __init__(self, opt, prefix: Path):
        self.opt, self.prefix, self.lib = opt, prefix, prefix / opt("--libdir")
        self.home = opt("--work") / "home"

    def env(self, **extra) -> dict:
        env = {k: v for k, v in os.environ.items() if not k.startswith(("BLASIUS_", "XDG_", "LD_"))}
        return env | {"LD_LIBRARY_PATH": str(self.lib), "HOME": str(self.home)} | extra

    def threads(self, *args, **extra) -> tuple[str, str]:
        """The number of threads the program gets, and the file that said so."""
        out = run([self.opt("--program"), *args], env=self.env(**extra), cwd=self.home)
        found = re.search(r"^threads=(\S+) origin=(.*?)(?::\d+)?$", out, re.M)
        assert found, out
        return found[1], os.path.normpath(found[2])

    def info(self) -> str:
        """The file `blasius info` names."""
        out = run([self.prefix / "bin" / "blasius", "info"], env=self.env(), cwd=self.home)
        return re.search(r"config file: (\S+)", out)[1]

    def opened(self, *args, **extra) -> list[str]:
        """Every path the program looks for."""
        out = run([self.opt("--program"), *args], cwd=self.home, env=self.env(LD_PRELOAD=str(self.opt("--recorder")), **extra))
        return [os.path.normpath(self.home / p) for p in re.findall(r"^open: (.*)$", out, re.M)]


@pytest.fixture(scope="module")
def opt(request):
    work = request.config.getoption("--work")
    shutil.rmtree(work, ignore_errors=True)
    # What a guess would find: the home directory, which is also the current one.
    home = work / "home"
    for place in (".config/blasius", ".blasius", "etc/blasius", "."):
        write(home / place / "blasius.toml", 66)
    write(home / ".blasius.toml", 66)
    return request.config.getoption


@pytest.fixture(scope="module")
def default(opt) -> Installed:
    prefix = opt("--work") / "default"
    run(["cmake", "--install", opt("--build"), "--prefix", prefix, "--component", "BLASius_Runtime"])
    return Installed(opt, prefix)


@pytest.fixture(scope="module")
def configured(opt) -> tuple[Installed, Path]:
    """A build with -DBLASIUS_CONFIG_DIR, and that directory."""
    work = opt("--work")
    chosen, build = work / "site" / "blasius", work / "build"
    run(["cmake", "-S", opt("--src"), "-B", build, "-G", "Ninja", f"-DCMAKE_C_COMPILER={opt('--cc')}",
         f"-DCMAKE_CXX_COMPILER={opt('--cxx')}", f"-DCMAKE_INSTALL_LIBDIR={opt('--libdir')}", "-DBLASIUS_BASELINE_LINK=none",
         "-DBLASIUS_FORTRAN_ADAPTERS=OFF", f"-DBLASIUS_CONFIG_DIR={chosen}/"])
    run(["cmake", "--build", build, "--target", "blasius", "blasius_command"])
    prefix = work / "configured"
    # Only these two were built, so they are copied and not installed.
    for f in build.glob("libblasius.so.*"):
        (prefix / opt("--libdir")).mkdir(parents=True, exist_ok=True)
        shutil.copy2(f, prefix / opt("--libdir"), follow_symlinks=False)
    (prefix / "bin").mkdir()
    shutil.copy2(next(p for p in build.rglob("blasius") if p.is_file()), prefix / "bin")
    return Installed(opt, prefix), chosen / "blasius.toml"


def test_default_place(default):
    file = default.prefix / "etc" / "blasius" / "blasius.toml"
    assert not file.exists(), "the install wrote a configuration file"
    assert default.threads()[0] == "(unset)"
    assert default.info() == str(file)
    write(file, 3)
    try:
        assert default.threads() == ("3", str(file))
        assert str(file) in default.opened(), "record_opens.cpp does not see the configuration file being read"
    finally:
        file.unlink()


def test_no_opt_in_reads_neither_etc_nor_home(default):
    looked = default.opened()
    assert str(default.prefix / "etc" / "blasius" / "blasius.toml") in looked
    # The loader's own files are opened before a preloaded library can see it.
    assert not [p for p in looked if p.startswith("/etc/")], looked
    assert not [p for p in looked if p.startswith(str(default.home))], looked


@pytest.mark.parametrize("how", ["variable", "code"])
def test_run_time_choice_wins(default, how, opt):
    beside = write(default.prefix / "etc" / "blasius" / "blasius.toml", 3)
    mine = write(opt("--work") / "mine.toml", 5)
    args, extra = ([], {"BLASIUS_CONFIG": str(mine)}) if how == "variable" else ([mine], {})
    try:
        assert default.threads(*args, **extra) == ("5", str(mine))
        looked = default.opened(*args, **extra)
        assert str(mine) in looked and str(beside) not in looked, "one file is read"
        # An opt-in may name a file in the home directory.
        own = default.home / ".config" / "blasius" / "blasius.toml"
        assert default.threads(BLASIUS_CONFIG=str(own)) == ("66", str(own))
    finally:
        beside.unlink()


def test_directory_set_at_configure(configured, opt):
    installed, file = configured
    beside = write(installed.prefix / "etc" / "blasius" / "blasius.toml", 3)
    assert installed.info() == str(file)
    assert installed.threads()[0] == "(unset)", "the file beside the library was read too"
    write(file, 4)
    assert installed.threads() == ("4", str(file))
    looked = installed.opened()
    assert str(file) in looked and str(beside) not in looked, "one file is read"
    mine = write(opt("--work") / "mine.toml", 5)
    assert installed.threads(BLASIUS_CONFIG=str(mine)) == ("5", str(mine))
    assert installed.threads(mine) == ("5", str(mine))
    assert installed.threads(BLASIUS_CONFIG="")[0] == "(unset)"


def test_relative_directory_is_refused(opt):
    p = subprocess.run(["cmake", "-S", str(opt("--src")), "-B", str(opt("--work") / "relative"), "-G", "Ninja",
                        "-DBLASIUS_BASELINE_LINK=none", "-DBLASIUS_FORTRAN_ADAPTERS=OFF", "-DBLASIUS_CONFIG_DIR=etc/blasius"],
                       text=True, capture_output=True)
    assert p.returncode != 0
    assert "BLASIUS_CONFIG_DIR: 'etc/blasius' is not an absolute path" in " ".join(p.stderr.split())
