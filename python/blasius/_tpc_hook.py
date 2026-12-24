# SPDX-License-Identifier: Apache-2.0
"""Register the threadpoolctl controller without importing threadpoolctl.

``import blasius`` calls :func:`install`. If threadpoolctl is already imported the
controller module (``blasius._threadpoolctl``) is imported at once, which registers the
controller. Otherwise a finder is put at the front of :data:`sys.meta_path`; it finds
nothing itself, and the first time anything imports ``threadpoolctl`` it wraps that module's
loader so the controller registers right after threadpoolctl's own body has run, then removes
itself. Without threadpoolctl installed it is never triggered; it costs one string comparison
per later import until threadpoolctl is first imported.

Nothing here may break the importer's own import of threadpoolctl, so a failure to register is
swallowed (the controller's absence only means threadpoolctl does not list BLASius).
"""

from __future__ import annotations

import importlib.abc
import importlib.util
import sys

__all__ = ["install"]


def _register() -> None:
    try:
        from . import _threadpoolctl  # noqa: F401  (registers the controller on import)
    except Exception:
        pass


class _RegisterAfterImport(importlib.abc.MetaPathFinder):
    """Wrap the loader of threadpoolctl so the controller registers once the module has run."""

    def find_spec(self, fullname, path=None, target=None):
        if fullname != "threadpoolctl":
            return None
        self.remove()
        spec = importlib.util.find_spec(fullname)
        loader = None if spec is None else spec.loader
        exec_module = getattr(loader, "exec_module", None)
        if exec_module is None:
            return spec

        def run(module):
            exec_module(module)
            _register()

        loader.exec_module = run
        return spec

    def remove(self) -> None:
        try:
            sys.meta_path.remove(self)
        except ValueError:
            pass


def install() -> None:
    """Register now if threadpoolctl is loaded, else on its first import."""
    if "threadpoolctl" in sys.modules:
        _register()
    else:
        sys.meta_path.insert(0, _RegisterAfterImport())
