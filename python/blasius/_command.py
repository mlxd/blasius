# SPDX-License-Identifier: Apache-2.0
"""The ``blasius`` console script, which is also ``python -m blasius``: ``blasius info``,
``blasius bench`` and ``blasius run``.

``blasius run`` runs a Python program with NumPy and SciPy served by BLASius
(:mod:`blasius._run`). The other two are done by the ``blasius`` executable installed in the
package (``blasius/bin``), so they need no Python either. ``blasius info`` shows the
providers found, the Active provider and where each setting came from.
``blasius bench`` ranks the providers this machine has and prints the ``auto``
configuration lines, and with ``--write`` puts them in the wheel's
``etc/blasius/blasius.toml``; a wheel can't run anything at install, so it is
an explicit command (ADR 0007).

This script runs the executable, handing on the lib dirs of installed
scipy-openblas and oneMKL wheels so the words ``scipy-openblas`` and ``mkl`` can find them, as
they can after ``import blasius``.
"""

from __future__ import annotations

import os
import sys
from pathlib import Path

from . import _provider_lib_dirs


def executable() -> Path:
    """The ``blasius`` executable inside the package."""
    return Path(__file__).resolve().parent / "bin" / "blasius"


def main() -> None:
    """Run a Python program for ``run``. Otherwise replace this process with the executable,
    passing the arguments on."""
    if sys.argv[1:2] == ["run"]:
        from ._run import main as run

        return run(sys.argv[2:])
    exe = executable()
    args = [str(exe)]
    for word, w, lib_dir in _provider_lib_dirs():
        args += ["--discovery-dir", f"{word}:{w}:{lib_dir}"]
    args += sys.argv[1:]
    sys.stdout.flush()
    os.execv(exe, args)


if __name__ == "__main__":
    main()
