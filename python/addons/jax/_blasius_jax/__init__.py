# SPDX-License-Identifier: Apache-2.0
"""JAX's own CPU LAPACK calls through BLASius: the add-on behind ``pip install blasius[jax]``.

There is nothing to import from here. ``import blasius.dropin`` finds this module by its entry point and
calls :func:`after` when the program imports JAX (:mod:`blasius._addons`).

Up to jaxlib 0.12.1, JAX takes its LAPACK from SciPy, which :mod:`blasius.dropin` serves already, so
nothing is left to do. From 0.12.2 on, jaxlib has a LAPACK built in. JAX reaches it through handlers, C
functions that ``jaxlib.lapack.registrations()`` lists by name and that JAX registers with XLA when it
is imported. This module puts the handlers of ``libblasius_jax.so`` into that list. They are JAX's own
code, compiled against the LAPACK of BLASius.

``registrations()`` is no public interface of jaxlib. So only the versions that were tested are touched.
"""

from __future__ import annotations

import ctypes
import logging
import re
import sys
from pathlib import Path
from types import ModuleType

# The first jaxlib with a LAPACK of its own, and the last one that this package was tested with.
_FIRST = (0, 12, 2)
_LAST = (0, 12, 2)

_LIBRARY = Path(__file__).with_name("libblasius_jax.so")


def after(lapack: ModuleType) -> None:
    """Act on ``jaxlib.lapack``, which was just imported. JAX has not called it yet."""
    version = sys.modules["jaxlib"].__version__
    release = tuple(int(part) for part in re.findall(r"\d+", version)[:3])
    if release < _FIRST:
        return
    if release > _LAST:
        _untested(version)
        return
    _serve(lapack)


def _untested(version: str) -> None:
    """A jaxlib newer than the tested ones: leave JAX as it is, and say so."""
    logging.getLogger("blasius").warning(
        "JAX keeps its own LAPACK: this version of blasius-jax was tested up to jaxlib %s, and this is jaxlib %s. "
        "NumPy and SciPy are served by BLASius. Look for a newer blasius-jax.", ".".join(map(str, _LAST)), version)


def _serve(lapack: ModuleType) -> None:
    """Replace each handler in ``registrations()`` that the library has too."""
    library = ctypes.CDLL(str(_LIBRARY))  # never closed
    capsule = ctypes.pythonapi.PyCapsule_New
    capsule.restype = ctypes.py_object
    capsule.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_void_p]

    def ours(name: str, handler: object) -> object:
        function = getattr(library, name, None) if name.startswith("lapack_") else None
        return handler if function is None else capsule(ctypes.cast(function, ctypes.c_void_p), None, None)

    table = {platform: [(name, ours(name, handler), api) for name, handler, api in targets]
             for platform, targets in lapack.registrations().items()}
    lapack.registrations = lambda: table
