# SPDX-License-Identifier: Apache-2.0
"""examples/tutorials/rust: one program, linked to an installed BLASius and to the wheel's.

The crates come from crates.io, at the versions in Cargo.lock; cargo keeps them, so later runs need
no network. Nothing is written beside the sources.
"""

import json
import re
import subprocess

import pytest
from programs import ROOT, run, table

SOURCE = ROOT / "examples" / "tutorials" / "rust"
PERMISSIVE = {"MIT", "Apache-2.0", "Apache-2.0 WITH LLVM-exception", "BSD-2-Clause", "BSD-3-Clause", "ISC", "Zlib", "Unicode-3.0"}


@pytest.fixture(scope="session")
def cargo(request, work):
    """Run cargo on the program; returns the finished process, whatever its status."""
    def call(command: str, env, *args) -> subprocess.CompletedProcess:
        return subprocess.run([request.config.getoption("--cargo"), command, "--locked", "--manifest-path", SOURCE / "Cargo.toml",
                               *args], env=env | {"CARGO_TARGET_DIR": str(work / "target")}, text=True, capture_output=True)
    return call


def build(cargo, env, *features):
    p = cargo("build", env, "--jobs", "2", *features)
    assert p.returncode == 0, p.stderr


def check(work, env, library_dir, second):
    """The program's numbers, and the library it says did the work, before and after a change from outside."""
    program = work / "target" / "debug" / "gaussian-process"
    out = run([program], env=env).stdout
    assert table() in out, out
    assert out.splitlines()[-1].endswith("libblasius_openblas_lp64" + second[1].suffix), out
    assert str(library_dir.resolve()) in out.splitlines()[-1], out
    other = run([program], env=env | {"BLASIUS_DENSE_PROVIDER": second[0]}).stdout
    assert table() in other, other
    assert other.splitlines()[-1].endswith(str(second[1])), other


def test_installed_blasius_without_python(cargo, work, prefix, no_python, second):
    env, record = no_python
    env = env | {"PKG_CONFIG_PATH": str(prefix / "lib" / "pkgconfig")}
    build(cargo, env)
    check(work, env, prefix / "lib", second)
    assert not record.exists(), record.read_text()


def test_unpacked_wheel_without_python(cargo, work, unpacked, no_python, second):
    """The wheel is a zip file with pkg-config files in it: unpacked, it is an installed BLASius."""
    env, record = no_python
    env = env | {"PKG_CONFIG_PATH": str(unpacked / "lib" / "pkgconfig")}
    build(cargo, env)
    check(work, env, unpacked / "lib", second)
    assert not record.exists(), record.read_text()


def test_wheel(cargo, work, wheel, env, second):
    env = env | {"PYTHON": wheel["python"]}
    build(cargo, env, "--features", "wheel")
    lib = run([wheel["python"], "-c", "import blasius; print(blasius.get_lib_dir())"], env=env).stdout.strip()
    check(work, env, type(work)(lib), second)


def test_neither_way_falls_back_to_the_other(cargo, work, prefix, wheel, no_python, env):
    """Each says what is missing, even where the other would work. It also shows that `no_python` catches Python."""
    trapped, record = no_python
    p = cargo("build", trapped | {"PKG_CONFIG_PATH": str(prefix / "lib" / "pkgconfig")}, "--features", "wheel")
    assert p.returncode != 0 and "pip install blasius" in p.stderr, p.stderr
    assert "import blasius" in record.read_text()

    empty = work / "no-packages"
    empty.mkdir(exist_ok=True)
    p = cargo("build", env | {"PYTHON": wheel["python"], "PKG_CONFIG_LIBDIR": str(empty)})
    assert p.returncode != 0 and "PKG_CONFIG_PATH" in p.stderr, p.stderr


def test_the_crates_are_permissive(cargo, env):
    """Every licence that a crate in Cargo.lock names, used on this platform or not."""
    p = cargo("metadata", env, "--format-version", "1")
    assert p.returncode == 0, p.stderr
    crates = [c for c in json.loads(p.stdout)["packages"] if c["source"]]
    assert crates
    for crate in crates:
        named = {part.strip(" ()") for part in re.split(r" OR | AND |/", crate["license"] or "none")}
        assert named <= PERMISSIVE, f"{crate['name']} {crate['version']}: {crate['license']}"
