# SPDX-License-Identifier: Apache-2.0
"""Serve the NumPy and SciPy wheels from PyPI through BLASius, unchanged.

Import it before anything that imports NumPy or SciPy, and change nothing else::

    import blasius.dropin  # first
    import numpy as np

    np.linalg.solve(a, b)  # served by BLASius

From then on every BLAS and LAPACK call of the two packages goes to BLASius, on both dense
Slots: NumPy uses 64-bit integers and SciPy 32-bit ones. The provider is the one BLASius
would use anywhere, the Shipped baseline unless something else is configured, and a Swap
(:func:`blasius.set_provider`) moves NumPy and SciPy too.

The import raises :class:`RuntimeError` when NumPy or SciPy is already imported: their
calls are bound to the OpenBLAS they bundle by then, and nothing here can move them. It
raises :class:`ImportError` where BLASius has no drop-in libraries (macOS).

An optional package can serve another package, such as JAX, behind this same import. It acts when the
program imports that one, which must not have happened yet either. Nothing here imports the two
(:mod:`blasius._addons`).

It lasts for the life of the process and holds for that process only. A forked child has
it; a spawned one must import this module again, also before NumPy. ``import blasius``
alone never does any of this. :func:`report` names the modules that still call another
BLAS or LAPACK. ``python -m blasius run <script>`` does both for a program that is not to be
changed. See ``docs/DROP_IN.md``.
"""

from __future__ import annotations

import ctypes
import os
import sys
from types import ModuleType

from . import _addons, dense_ilp64, dense_lp64, get_lib_dir, scan_bypasses
from ._layout import DROPIN_LIBRARIES

__all__ = ["report"]

# The last line of every report: what it cannot know.
_UNSEEN = "Not seen here: a BLAS or LAPACK built into a module, as jaxlib has from 0.12.2 on."


def _activate() -> None:
    """Put the ``scipy_`` names of the drop-in libraries in the process's global scope.

    The loader looks there before it looks in the OpenBLAS a wheel bundles, for every
    extension module it loads from now on.
    """
    late = [name for name in ("numpy", "scipy") if sys.modules.get(name) is not None]
    if late:
        raise RuntimeError(
            f"blasius.dropin was imported after {' and '.join(late)}, whose BLAS and LAPACK calls are already bound "
            "to the bundled OpenBLAS. Import it first, before anything that imports NumPy or SciPy.")
    late = _addons.late()
    if late:
        names = " and ".join(late)
        raise RuntimeError(f"blasius.dropin was imported after {names}, whose BLAS and LAPACK calls are already bound. "
                           f"Import it first, before anything that imports {names}.")
    if not DROPIN_LIBRARIES:
        raise ImportError("this build of BLASius has no drop-in libraries: they need Linux on x86_64 or aarch64",
                          name=__name__)
    for name in DROPIN_LIBRARIES:
        # ctypes never closes a library.
        ctypes.CDLL(os.path.join(get_lib_dir(), name), mode=os.RTLD_NOW | os.RTLD_GLOBAL)
    _addons.install()


def _elsewhere() -> dict[tuple[str, str], int]:
    """How many routines each loaded module takes from which other library, by their paths."""
    found: dict[tuple[str, str], int] = {}
    for slot in (dense_lp64, dense_ilp64):
        for b in scan_bypasses(slot):
            found[b.consumer, b.object] = found.get((b.consumer, b.object), 0) + b.routines
    return found


def _has_wheel_names(library: str) -> bool:
    """Whether a loaded library has the ``scipy_`` names, as the OpenBLAS of the PyPI wheels does."""
    try:
        lib = ctypes.CDLL(library, mode=os.RTLD_LAZY | os.RTLD_NOLOAD)
    except OSError:
        return False
    return any(hasattr(lib, name) for name in ("scipy_ddot_", "scipy_ddot_64_"))


def report() -> str:
    """Which modules loaded so far call another BLAS or LAPACK library, by name, as text to print.

    Each line has the module, the number of routines and the library that serves them. NumPy and
    SciPy from conda or a Linux distribution are among them: they look for other names than the
    PyPI packages, so this import changes nothing for them, and the text says so.

    :func:`blasius.scan_bypasses` gives the same as data, for one Slot. What it can't see is not in
    the text either: a BLAS built into a module, as the last line says, and routines looked up while
    the program runs.
    """
    found = _elsewhere()
    if not found:
        return f"No loaded module calls another BLAS or LAPACK library than BLASius.\n{_UNSEEN}"
    names: dict[str, str] = {}
    for name, module in list(sys.modules.items()):
        origin = getattr(vars(module).get("__spec__"), "origin", None) if isinstance(module, ModuleType) else None
        if isinstance(origin, str):
            names.setdefault(origin, name)
    lines = ["These loaded modules call another BLAS or LAPACK library, not BLASius:"]
    # The real file: a path may have `..` in it, and libcblas.so.3 may be a link to an OpenBLAS.
    lines += sorted(f"  {names.get(module, module)}: {count} routine{'s' if count > 1 else ''} of {os.path.realpath(library)}"
                    for (module, library), count in found.items())
    unreached = {names.get(module, "").partition(".")[0] for module, library in found if not _has_wheel_names(library)}
    unreached &= {"numpy", "scipy"}
    if unreached:
        packages = " and ".join({"numpy": "NumPy", "scipy": "SciPy"}[p] for p in sorted(unreached))
        lines.append(f"blasius.dropin changes nothing for {packages} here. It serves the packages from PyPI; those of conda and "
                     "Linux distributions call a BLAS by other names (cblas_dgemm, dgesv_): see docs/DROP_IN_SYSTEM.md.")
    lines.append(_UNSEEN)
    return "\n".join(lines)


_activate()
