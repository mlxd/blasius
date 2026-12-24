# SPDX-License-Identifier: Apache-2.0
"""``python -m blasius run``: a Python program, unchanged, with NumPy and SciPy served by BLASius.

It imports :mod:`blasius.dropin` and then runs the program in this process as ``python`` itself
would: the same ``__main__``, ``sys.argv``, ``sys.path``, traceback and exit status. When the
program ends it logs a Warning if a loaded module still calls another BLAS or LAPACK
(:func:`blasius.dropin.report`).

Importing in this process, rather than setting ``LD_PRELOAD``, leaves the programs it starts alone.
Of the processes ``multiprocessing`` starts, forked ones are served, and so are those of a fork
server, which is told to import :mod:`blasius.dropin` first. Spawned ones are not. See
``docs/DROP_IN.md``.
"""

from __future__ import annotations

import atexit
import builtins
import logging
import os
import pkgutil
import runpy
import sys
from importlib.machinery import SourceFileLoader
from types import ModuleType

from . import explain

USAGE = """\
usage: python -m blasius run <script> [arguments]
       python -m blasius run -m <module> [arguments]

Run a Python program, unchanged, with the BLAS and LAPACK calls of NumPy and SciPy served by
BLASius. Both have to be the packages from PyPI, on Linux. Choose the provider in the environment:

  BLASIUS_DENSE_ALL_PROVIDER=mkl python -m blasius run app.py

A Warning at the end names the modules that called another BLAS or LAPACK, if any did. Python's own
options go before -m: python -X dev -m blasius run app.py
"""


def main(args: list[str]) -> None:
    """Run the program that ``args`` names. Returns, or raises, as the program does."""
    if args[:1] in (["-h"], ["--help"]):
        print(USAGE, end="")
        return
    module = args[:1] == ["-m"]
    program = args[1:] if module else args
    if not program or (program[0].startswith("-") and not module):
        sys.stderr.write(USAGE)
        sys.exit(2)
    try:
        from . import dropin
    except (ImportError, RuntimeError) as e:
        sys.exit(f"blasius run: {e}")
    atexit.register(_warn, dropin, os.getpid())
    _execute(program, module)


def _warn(dropin: ModuleType, pid: int) -> None:
    """At exit: the modules BLASius didn't serve, unless a forked child gets here."""
    if os.getpid() == pid and explain()["log"].value not in ("off", "error") and dropin._elsewhere():
        logging.getLogger("blasius").warning("%s", dropin.report())


def _execute(program: list[str], module: bool) -> None:
    """Run ``program`` as ``__main__`` with its own arguments, as ``python`` does."""
    name = program[0]
    sys.argv[:] = ["-m", *program[1:]] if module else program  # runpy replaces the "-m"
    main_module = ModuleType("__main__")
    main_module.__builtins__ = builtins
    if sys.version_info < (3, 14):
        main_module.__annotations__ = {}  # there from the start before annotations became lazy
    sys.modules["__main__"] = main_module
    # Only now: multiprocessing remembers the __main__ it is imported under. The import has to come
    # before NumPy in a fork server, so it takes the place of the default, the program itself.
    import multiprocessing

    multiprocessing.set_forkserver_preload(["blasius.dropin"])

    try:
        path = os.getcwd() if name == "." else os.path.join(os.getcwd(), name)
        if module:
            _set_first_path(os.getcwd())
            runpy._run_module_as_main(name)  # what `python -m` calls
        elif pkgutil.get_importer(path) is not None:  # a directory or a zip file
            if sys.flags.safe_path:
                sys.path.insert(0, path)  # `python -P` keeps only the script's directory out
            _set_first_path(path)
            runpy._run_module_as_main("__main__", alter_argv=False)
        else:
            loader = SourceFileLoader("__main__", path)
            try:
                source = loader.get_data(path)
            except OSError as e:
                sys.stderr.write(f"blasius run: can't open file {path!r}: [Errno {e.errno}] {e.strerror}\n")
                sys.exit(2)
            _set_first_path(os.path.dirname(os.path.realpath(path)))
            main_module.__file__ = path
            main_module.__cached__ = None
            main_module.__loader__ = loader
            exec(compile(source, path, "exec", dont_inherit=True), main_module.__dict__)
    except SystemExit:
        raise
    except BaseException as e:
        _hide_launcher(e)
        raise


def _set_first_path(entry: str) -> None:
    """Replace the entry the interpreter put first for this launcher by the program's own."""
    if not sys.flags.safe_path:
        sys.path[0] = entry


def _hide_launcher(error: BaseException) -> None:
    """Have the traceback of ``error`` begin with the program's first frame.

    The interpreter still handles the exception, and so sets the exit status (or, for
    KeyboardInterrupt, dies by the signal): only what ``sys.excepthook`` is given changes.
    """
    first = error.__traceback__.tb_next  # below _execute
    hook = sys.excepthook

    def show(kind, value, traceback) -> None:
        sys.excepthook = hook
        if value is error:
            traceback = first
            error.__traceback__ = first
        hook(kind, value, traceback)

    sys.excepthook = show
