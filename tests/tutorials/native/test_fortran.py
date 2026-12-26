# SPDX-License-Identifier: Apache-2.0
"""docs/tutorials/fortran.md, and its program: examples/tutorials/fortran, with one compiler."""

import shutil

import pytest
from page import check_page
from programs import ROOT, check_program, run

SOURCE = ROOT / "examples" / "tutorials" / "fortran"


@pytest.fixture(scope="module", autouse=True)
def compiler(request) -> str:
    name = request.config.getoption("--fc")
    if shutil.which(name) is None:
        pytest.skip(f"BLASIUS_SKIP: no {name}")
    return name


@pytest.fixture(scope="module")
def program(work, prefix, env, compiler):
    tree = work / "build-fortran"
    run(["cmake", "--fresh", "-S", SOURCE, "-B", tree, f"-DCMAKE_PREFIX_PATH={prefix}", f"-DCMAKE_Fortran_COMPILER={compiler}"],
        env=env)
    run(["cmake", "--build", tree], env=env)
    return tree / "gaussian_process"


def test_program(program, env, second):
    check_program(program, env, second)


def test_page(reader, env):
    check_page("fortran", reader[0], env, reader[1])


def test_without_the_module(tmp_path, prefix, env, compiler, second):
    """A program that knows nothing of BLASius: the link line of the page is the whole change."""
    text = (SOURCE / "gaussian_process.f90").read_text()
    plain = "".join(line for line in text.splitlines(keepends=True) if "blasius" not in line.lower() and "info%" not in line)
    assert "blasius" not in plain.lower() and "dpotrf" in plain
    (tmp_path / "plain.f90").write_text(plain)
    lib = prefix / "lib"
    run([compiler, "plain.f90", f"-L{lib}", f"-Wl,-rpath,{lib}", "-lblasius_fortran", "-lblasius", "-o", "plain"],
        cwd=tmp_path, env=env)
    log = run([tmp_path / "plain"], env=env | {"BLASIUS_LOG": "info", "BLASIUS_DENSE_PROVIDER": second[0]}).stderr
    assert f"opened provider '{second[1]}'" in log, log
