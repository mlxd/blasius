# SPDX-License-Identifier: Apache-2.0
"""examples/tutorials/c: the program, built with CMake and with one compiler command."""

import shlex
import subprocess

import pytest
from programs import ROOT, run, table

SOURCE = ROOT / "examples" / "tutorials" / "c"


def compile_command(program, prefix, env, cc) -> None:
    """The command at the head of the source, as a user types it."""
    text = (SOURCE / "gaussian_process.c").read_text()
    lines = [line.removeprefix(" *").strip() for line in text.split("*/")[0].splitlines()]
    start = next(i for i, line in enumerate(lines) if line.startswith("cc "))
    command = lines[start]
    while command.endswith("\\"):
        start += 1
        command = command.removesuffix("\\") + lines[start]
    assert "-o gaussian_process" in command, command
    command = command.replace("cc ", f"{shlex.quote(cc)} ", 1).replace("-o gaussian_process", f"-o {shlex.quote(str(program))}")
    run(["sh", "-c", command], cwd=SOURCE, env=env | {"PKG_CONFIG_PATH": str(prefix / "lib" / "pkgconfig")})


@pytest.fixture(scope="module", params=["cmake", "pkg-config"])
def program(request, work, prefix, env):
    cc = request.config.getoption("--cc")
    if request.param == "cmake":
        tree = work / "build-c"
        run(["cmake", "--fresh", "-S", SOURCE, "-B", tree, f"-DCMAKE_PREFIX_PATH={prefix}", f"-DCMAKE_C_COMPILER={cc}",
             "-DCMAKE_C_FLAGS=-Wall -Wextra -Werror"], env=env)
        run(["cmake", "--build", tree], env=env)
        return tree / "gaussian_process"
    path = work / "gaussian_process"
    path.unlink(missing_ok=True)
    compile_command(path, prefix, env, cc)
    return path


def test_the_predictions(program, env):
    assert table() in run([program], env=env).stdout


def test_the_environment_changes_the_provider(program, env, second):
    spec, library = second
    first = run([program], env=env).stdout
    other = run([program], env=env | {"BLASIUS_DENSE_PROVIDER": spec}).stdout
    assert table() in other, other
    assert "libblasius_openblas_lp64" in first.splitlines()[-1] and str(library) not in first, first
    assert other.splitlines()[-1].endswith(str(library)), other


def test_a_provider_that_is_not_there(program, env):
    """BLASius warns, and the Shipped baseline does the work."""
    p = subprocess.run([program], env=env | {"BLASIUS_DENSE_PROVIDER": "/nowhere/libnone.so"}, text=True, capture_output=True)
    assert p.returncode == 0 and "/nowhere/libnone.so" in p.stderr, p.stderr
    assert table() in p.stdout, p.stdout
    assert "libblasius_openblas_lp64" in p.stdout.splitlines()[-1], p.stdout
