# SPDX-License-Identifier: Apache-2.0
"""The optional packages behind ``import blasius.dropin``.

NumPy and SciPy need nothing beyond the drop-in libraries. A package that calls its BLAS or LAPACK in
another way can be served by an add-on: a distribution of its own that registers an entry point in the
group ``blasius.dropin``.

* The **name** of the entry point is the trigger, the module whose import the add-on acts on.
* Its **value** is an object, such as a module, with either or both of two functions. ``before()`` is
  called just before the code of the trigger runs, and ``after(module)`` just after it.

:mod:`blasius.dropin` calls :func:`late` and :func:`install`. Neither imports an add-on or its trigger:
the add-on is imported when the program imports the trigger, and never in a program that doesn't. What an
add-on raises reaches that ``import`` statement, as an error of the trigger's own code would. When the
program tries the import again, the add-on is called again.
"""

from __future__ import annotations

import importlib.abc
import sys
from importlib.metadata import EntryPoint, entry_points

__all__ = ["GROUP", "install", "late"]

GROUP = "blasius.dropin"


def late() -> list[str]:
    """The triggers of the installed add-ons that are imported already: too late to act on them."""
    return sorted({e.name for e in entry_points(group=GROUP) if sys.modules.get(e.name) is not None})


def install() -> None:
    """Have each installed add-on act when its trigger is imported. Costs nothing without add-ons."""
    addons: dict[str, list[EntryPoint]] = {}
    for entry in entry_points(group=GROUP):
        addons.setdefault(entry.name, []).append(entry)
    if addons:
        sys.meta_path.insert(0, _Finder(addons))


class _Finder(importlib.abc.MetaPathFinder):
    """Finds nothing itself: it wraps the loader that the other finders give for a trigger."""

    def __init__(self, addons: dict[str, list[EntryPoint]]) -> None:
        self._addons = addons

    def find_spec(self, fullname, path=None, target=None):
        if fullname not in self._addons:
            return None
        for finder in list(sys.meta_path):
            find = getattr(finder, "find_spec", None)
            spec = None if finder is self or find is None else find(fullname, path, target)
            if spec is not None:
                # A program may only ask whether the module exists, so nothing has happened yet.
                if hasattr(spec.loader, "exec_module"):
                    spec.loader = _Loader(spec.loader, self)
                return spec
        return None

    def run(self, module, exec_module) -> None:
        name = module.__spec__.name
        hooks = [entry.load() for entry in self._addons.get(name, ())]
        for hook in hooks:
            getattr(hook, "before", _nothing)()
        exec_module(module)
        for hook in hooks:
            getattr(hook, "after", _nothing)(module)
        self._addons.pop(name, None)


class _Loader(importlib.abc.Loader):
    """Stands in for the trigger's own loader until the trigger runs, and then gives it back."""

    def __init__(self, loader, finder: _Finder) -> None:
        self._loader = loader
        self._finder = finder

    def __getattr__(self, name):
        return getattr(self._loader, name)

    def create_module(self, spec):
        return self._loader.create_module(spec)

    def exec_module(self, module) -> None:
        module.__spec__.loader = module.__loader__ = self._loader
        self._finder.run(module, self._loader.exec_module)


def _nothing(*_) -> None:
    pass
