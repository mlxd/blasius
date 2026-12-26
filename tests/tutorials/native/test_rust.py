# SPDX-License-Identifier: Apache-2.0
"""docs/tutorials/rust.md, and its program: examples/tutorials/rust, linked to an installed BLASius and
to the wheel's.

The crates come from crates.io, at the versions in Cargo.lock; cargo keeps them, so later runs need
no network. Nothing is written beside the sources.
"""

import json
import re
import subprocess
from pathlib import Path

import pytest
from page import check_page, commands
from programs import ROOT, check_program, run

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
    """The program's output, and that it runs on the BLASius in `library_dir`."""
    program = work / "target" / "debug" / "gaussian-process"
    check_program(program, env, second)
    log = run([program], env=env | {"BLASIUS_LOG": "info"}).stderr
    assert f"opened provider '{library_dir.resolve()}/blasius/libblasius_openblas_lp64" in log, log


def test_installed_blasius_without_python(cargo, work, prefix, no_python, second):
    env, record = no_python
    env = env | {"PKG_CONFIG_PATH": str(prefix / "lib" / "pkgconfig")}
    build(cargo, env)
    check(work, env, prefix / "lib", second)
    assert not record.exists(), record.read_text()


def test_named_folder_without_python(cargo, work, unpacked, no_python, second):
    """BLASIUS_LIB_DIR needs no pkg-config either."""
    env, record = no_python
    env = env | {"BLASIUS_LIB_DIR": str(unpacked / "lib"), "PKG_CONFIG": "/nowhere/pkg-config"}
    build(cargo, env)
    check(work, env, unpacked / "lib", second)
    assert not record.exists(), record.read_text()

    p = cargo("build", env | {"BLASIUS_LIB_DIR": "/nowhere"})
    assert p.returncode != 0 and "BLASIUS_LIB_DIR named the folder `/nowhere`" in p.stderr, p.stderr


def test_page(request, work, wheel, scipy_openblas, env, tmp_path):
    """The whole page, with the wheel and then with the same wheel unpacked."""
    packages = tmp_path / "packages"
    packages.mkdir()
    (packages / "scipy_openblas32").symlink_to(scipy_openblas)
    python = ["env", f"PYTHONPATH={packages}", wheel["python"]]
    bin_dir = commands(tmp_path / "bin", {"python": python, "python3": python,
                                          "cargo": [request.config.getoption("--cargo"), "--quiet"]})
    # Beside the reader's files: the crates' tested versions, and the wheel, as if downloaded.
    folder = tmp_path / "gaussian-process"
    folder.mkdir()
    (folder / "Cargo.lock").write_bytes((SOURCE / "Cargo.lock").read_bytes())
    (folder / Path(wheel["wheel"]).name).symlink_to(wheel["wheel"])
    out = check_page("rust", tmp_path, env | {"CARGO_TARGET_DIR": str(work / "target"), "CARGO_BUILD_JOBS": "2"}, bin_dir)
    assert out.count("BLASius used libblasius_openblas_lp64") == 2, out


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
