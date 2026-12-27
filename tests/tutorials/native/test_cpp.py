# SPDX-License-Identifier: Apache-2.0
"""docs/tutorials/cpp.md, and its program: examples/tutorials/cpp."""

import subprocess

import pytest
from page import check_page
from programs import ROOT, check_program, run, table

SOURCE = ROOT / "examples" / "tutorials" / "cpp"


@pytest.fixture(scope="module")
def program(request, work, prefix, env):
    tree = work / "build-cpp"
    run(["cmake", "--fresh", "-S", SOURCE, "-B", tree, f"-DCMAKE_PREFIX_PATH={prefix}",
         f"-DCMAKE_CXX_COMPILER={request.config.getoption('--cxx')}", "-DCMAKE_CXX_FLAGS=-Wall -Wextra -Werror"], env=env)
    run(["cmake", "--build", tree], env=env)
    return tree / "gaussian_process"


def used(name: str) -> str:
    return table() + f"BLASius used {name}\n"


def test_program(program, env, second):
    check_program(program, env, second)


def test_it_changes_the_library_while_it_runs(program, env, second):
    """There and back, and over what the environment says."""
    spec, library = second
    baseline = f"libblasius_openblas_lp64{library.suffix}"
    assert run([program, spec, "shipped-baseline"], env=env).stdout == used(baseline) + used(library.name) + used(baseline)
    out = run([program, "shipped-baseline"], env=env | {"BLASIUS_DENSE_PROVIDER": spec}).stdout
    assert out == used(library.name) + used(baseline)


@pytest.mark.parametrize("name, message", [("/nowhere/libnone.so", "can't use"), ("mkl,no_such_key=1", "can't read")])
def test_a_name_that_it_cannot_use(program, env, name, message):
    p = subprocess.run([program, name], env=env, text=True, capture_output=True)
    assert p.returncode == 1 and f"{message} '{name}': " in p.stderr, p.stderr
    assert p.stdout.startswith(table()), p.stdout


def test_page(reader, env):
    check_page("cpp", reader[0], env, reader[1])
