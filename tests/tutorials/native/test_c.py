# SPDX-License-Identifier: Apache-2.0
"""docs/tutorials/c.md, and its program: examples/tutorials/c, built with CMake and with pkg-config."""

import shlex

import pytest
from page import check_page
from programs import ROOT, check_program, run

SOURCE = ROOT / "examples" / "tutorials" / "c"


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
    # The command of docs/CONSUMING.md.
    run(["sh", "-c", f'{shlex.quote(cc)} gaussian_process.c $(pkg-config --cflags --libs blasius) -lm '
                     f'-Wl,-rpath,"$(pkg-config --variable=libdir blasius)" -o {shlex.quote(str(path))}'],
        cwd=SOURCE, env=env | {"PKG_CONFIG_PATH": str(prefix / "lib" / "pkgconfig")})
    return path


def test_program(program, env, second):
    check_program(program, env, second)


def test_page(reader, env):
    check_page("c", reader[0], env, reader[1])
