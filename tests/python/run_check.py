# SPDX-License-Identifier: Apache-2.0
"""`python -m blasius run` with the NumPy and SciPy wheels from PyPI.

Run by wheel_check.py (test_run) as dropin_check.py is. Every program here is an ordinary script
that doesn't mention BLASius.

Cases:
    same      what a program sees and how it ends, against plain `python`, for a script by several
              spellings of its path, a directory, a zip file and `-m`
    served    NumPy and SciPy calls reach the provider named in the environment
    pools     which multiprocessing children are served: forked and fork server ones, not spawned ones
    warning   at the end, a Warning names the module that called another BLAS; nothing without one
    usage     the help, wrong arguments and a program that isn't there

Fixtures, by name: fortran_2 (its ddot returns twice the product), plain_module
(tests/dropin/wheel_module.c: calls ddot_ and cblas_ddot of another library).
"""

from __future__ import annotations

import os
import subprocess
import sys
import zipfile
from pathlib import Path

PYTHON = [sys.executable, "-B"]
LAUNCHER = [*PYTHON, "-m", "blasius", "run"]


def start(cmd: list, cwd: Path, **env: str) -> subprocess.CompletedProcess:
    return subprocess.run([str(c) for c in cmd], cwd=cwd, env=dict(os.environ, **env), stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True, timeout=240)


# What a program can see of how it was started.
SEEN = """
import pickle, sys
class Local: pass
g = {k: v if isinstance(v, (str, type(None))) else type(v).__name__ for k, v in globals().items()}
print(sorted(g.items()))
print(sys.argv, sys.path)
print(sys.modules["__main__"].__dict__ is globals(), type(pickle.loads(pickle.dumps(Local()))) is Local)
"""

# How a program can end; each is appended to a function call, so that a traceback has two frames.
ENDS = {
    "return": "pass",
    "status": "sys.exit(3)",
    "message": "sys.exit('no luck')",
    "error": "raise ValueError('wrong')",
    "chained": "\n    try: {}['a']\n    except KeyError as e: raise ValueError('wrong') from e",
    "group": "raise ExceptionGroup('two', [ValueError(1), TypeError(2)])",
    "interrupt": "import os, signal, time; os.kill(os.getpid(), signal.SIGINT); time.sleep(30)",
    "hook": "sys.excepthook = lambda k, v, t: print(k, v, t.tb_lineno, t is v.__traceback__); raise ValueError(4)",
    "atexit": "import atexit; atexit.register(lambda: print(__name__, Local)); raise ValueError(5)",
    "thread": "import threading, time; threading.Thread(target=lambda: (time.sleep(.2), print(Local))).start()",
}


def test_same(tmp_path) -> None:
    def compare(program: list, cwd: Path = tmp_path) -> subprocess.CompletedProcess:
        plain, launched = start([*PYTHON, *program], cwd), start([*LAUNCHER, *program], cwd)
        assert (launched.stdout, launched.stderr) == (plain.stdout, plain.stderr), program
        assert launched.returncode == plain.returncode, program
        return plain

    package = tmp_path / "package"
    (package / "inner").mkdir(parents=True)
    for file in ("app.py", "package/__init__.py", "package/__main__.py", "package/inner/app.py"):
        (tmp_path / file).write_text(SEEN)
    (tmp_path / "link.py").symlink_to("package/inner/app.py")
    with zipfile.ZipFile(tmp_path / "app.zip", "w") as z:
        z.writestr("__main__.py", SEEN)

    arguments = ["one", "--help", "-m", "two words"]
    for program in (["app.py"], ["./app.py"], [tmp_path / "app.py"], ["link.py"], ["package"], ["app.zip"], ["-m", "app"],
                    ["-m", "package"], ["-m", "package.inner.app"]):
        assert "Local" in compare([*program, *arguments]).stdout, program
    compare(["../app.py"], package)
    compare(["."], package)

    for name, end in ENDS.items():
        (tmp_path / "end.py").write_text(f"import sys\nclass Local: pass\ndef f():\n    {end}\nf()\n")
        for program in (["end.py"], ["-m", "end"]):
            result = compare(program)
            print(name, program, result.returncode)
    (tmp_path / "syntax.py").write_text("x = 1\nx x\n")
    assert "SyntaxError" in compare(["syntax.py"]).stderr
    compare(["-m", "syntax"])
    compare(["-m", "no_such_module"])
    compare(["package/inner"])  # a directory with nothing to run

    # Under -P only a directory or a zip file has an entry of its own on sys.path.
    for program in ("app.py", "package"):
        plain = start([*PYTHON, "-P", program], tmp_path)
        assert start([*PYTHON, "-P", "-m", "blasius", "run", program], tmp_path).stdout == plain.stdout, program


DOTS = """
import numpy as np
from scipy.linalg.blas import ddot
x, y = np.arange(1.0, 4.0), np.arange(4.0, 7.0)
print(np.dot(x, y), ddot(x, y))
"""


def doubling(fx) -> dict[str, str]:
    """The environment that gives SciPy a provider whose ddot returns twice the product. NumPy checks
    a dot product when it is imported, so it keeps the Shipped baseline. A build without the
    Adapters warns about all that this provider lacks: leave that out."""
    return {"BLASIUS_DENSE_LP64_PROVIDER": f"{fx['fortran_2']},prefix=fxn_", "BLASIUS_LOG": "error"}


def test_served(tmp_path, fx) -> None:
    (tmp_path / "dots.py").write_text(DOTS)
    assert start([*PYTHON, "dots.py"], tmp_path, **doubling(fx)).stdout == "32.0 32.0\n"
    script = Path(sys.executable).parent / "blasius"
    launchers = [LAUNCHER] + ([[script, "run"]] if script.exists() else [])
    for launcher in launchers:
        for program in (["dots.py"], ["-m", "dots"]):
            result = start([*launcher, *program], tmp_path, **doubling(fx))
            assert (result.returncode, result.stdout, result.stderr) == (0, "32.0 64.0\n", ""), result
    # NumPy's calls reach BLASius too: its first one finds that this provider doesn't exist.
    result = start([*LAUNCHER, "dots.py"], tmp_path, BLASIUS_DENSE_ILP64_PROVIDER="/nonexistent/libnone.so")
    assert (result.returncode, result.stdout) == (0, "32.0 32.0\n") and "/nonexistent/libnone.so" in result.stderr, result
    # The Shipped baseline, without any setting: right, and nothing to warn about.
    result = start([*LAUNCHER, "dots.py"], tmp_path)
    assert (result.returncode, result.stdout, result.stderr) == (0, "32.0 32.0\n", ""), result


POOLS = """
import multiprocessing
import numpy as np
from scipy.linalg.blas import ddot

def work(i):
    x, y = np.arange(1.0, 4.0), np.arange(4.0, 7.0)
    return float(np.dot(x, y)), float(ddot(x, y))

if __name__ == "__main__":
    for method in ("fork", "forkserver", "spawn"):
        with multiprocessing.get_context(method).Pool(2) as pool:
            print(method, *sorted(set(pool.map(work, range(8)))))
"""


def test_pools(tmp_path, fx) -> None:
    (tmp_path / "pools.py").write_text(POOLS)
    result = start([*LAUNCHER, "pools.py"], tmp_path, **doubling(fx))
    assert (result.returncode, result.stderr) == (0, ""), result
    assert result.stdout.splitlines() == ["fork (32.0, 64.0)", "forkserver (32.0, 64.0)", "spawn (32.0, 32.0)"]


def test_warning(tmp_path, fx) -> None:
    (tmp_path / "other.py").write_text("import ctypes, os, sys\nctypes.CDLL(sys.argv[1])\n"
                                       "if os.fork() == 0: sys.exit()\nos.wait()\nprint('done')\nsys.exit(3)\n")
    result = start([*LAUNCHER, "other.py", fx["plain_module"]], tmp_path)
    print(result.stderr)
    assert (result.returncode, result.stdout) == (3, "done\n")
    lines = result.stderr.splitlines()
    assert lines.pop().startswith("Not seen here: ")
    assert len(lines) == 3, "one report, of two libraries, and none from the forked child"
    assert "not BLASius" in lines[0]
    for line, library in zip(lines[1:], ("libdropin_blas_cplain", "libdropin_blas_plain")):
        assert line.startswith(f"  {fx['plain_module']}: 1 routine of ") and library in line
    assert start([*LAUNCHER, "other.py", fx["plain_module"]], tmp_path, BLASIUS_LOG="off").stderr == ""


def test_usage(tmp_path) -> None:
    for option in ("-h", "--help"):
        result = start([*LAUNCHER, option], tmp_path)
        assert result.returncode == 0 and result.stdout.startswith("usage: python -m blasius run ") and not result.stderr
    for arguments in ([], ["-m"], ["-c", "pass"]):
        result = start([*LAUNCHER, *arguments], tmp_path)
        assert result.returncode == 2 and result.stderr.startswith("usage: ") and not result.stdout
    result = start([*LAUNCHER, "absent.py"], tmp_path)
    assert result.returncode == 2 and f"can't open file '{tmp_path}/absent.py': [Errno 2]" in result.stderr
    # Too late is said in one line, not with a traceback.
    (tmp_path / "sitecustomize.py").write_text("import numpy\n")
    path = os.pathsep.join([str(tmp_path), os.environ["PYTHONPATH"]])
    result = start([*LAUNCHER, "absent.py"], tmp_path, PYTHONPATH=path)
    assert result.returncode == 1 and result.stderr.startswith("blasius run: blasius.dropin was imported after numpy")
