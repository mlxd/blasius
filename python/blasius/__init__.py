# SPDX-License-Identifier: Apache-2.0
"""BLASius: BLAS and LAPACK dynamic dispatch.

Importing this package loads libblasius, as the extension module's
``DT_NEEDED`` dependency (RTLD_LOCAL: the ``cblas_*`` names stay out of the
global scope). The import reads no configuration and opens no provider:
under the default ``load = "lazy"`` each Slot opens at its first use; under
``load = "eager"`` every configured Slot opens at the first BLAS call, or at an
explicit ``load_all()``. Until that first call
``set_config_file`` and ``set_config_text`` take effect, as in C and C++.

Configuration and introspection mirror the C++ wrapper (``blasius.hpp``) name
for name; there are no BLAS or LAPACK call wrappers:

``set_<field>(...)`` / ``default_<field>(...)``
    The Application override and the Consumer default of each field:
    ``provider``, ``baseline`` and ``auto_order`` per Slot, and the
    process-wide ``threads``, ``on_missing``, ``sparse_on_missing``, ``fortran_unserved``,
    ``nancheck``, ``row_major``, ``load``, ``log``, ``preload`` and ``adapter_pin_libs``. ``set_config_file`` and
    ``set_config_text`` inject a config file before the first BLAS call.
    Each request names the calling
    module and its file as its caller in ``explain``.

``explain(field, slot)`` / ``explain()``
    Where a field's value came from; with no argument, every field.
``get_slot_info``, ``get_coverage``, ``get_route``, ``get_bypasses``
    Per-Slot introspection, coverage and the per-routine query.
``scan_bypasses(slot)``
    The loaded modules, linked to BLASius or not, whose BLAS or LAPACK calls go to another
    library. ``blasius.dropin.report()`` gives it as text.
``lookup``, ``lookup_raw``, ``lookup_named``
    The address (an ``int``) of a routine, callable through ``ctypes``.
``load_all()``, ``set_num_threads``, ``get_num_threads``, ``get_effective_num_threads``
    The eager load and the thread endpoint. ``get_effective_num_threads()`` is the
    read-only query behind the threadpoolctl controller: the requested count, else the
    Active provider's own, else the physical cores; never 0.
``get_build_info()``
    What this libblasius was built with (the LAPACKE Adapter and its pinned
    entry pool).

Log records go to :mod:`logging`. ``import blasius`` installs a Consumer
default sink that forwards each record to ``logging.getLogger("blasius")``;
``set_log_sink(f)`` (Application override) and ``default_log_sink(f)`` take a
callable that receives a :class:`log_record`, and ``set_log_sink(None)`` brings
the forwarding sink back. The package never uses :mod:`warnings`.

``LAPACK_INFO_UNSERVED``, ``lapack_info_is_blasius(info)``, ``lapack_info_status(info)``
    Decode the ``info`` a LAPACKE routine returns for an Unserved routine.

threadpoolctl (when installed) lists BLASius: ``import blasius`` registers a controller
for ``libblasius`` without importing threadpoolctl (see ``docs/CONFIGURATION.md``).

A call returns its result, or a :class:`status` in its place; only invalid
input (``incomplete_identity``, ``unknown_key``, ``bad_value``) raises
:class:`ConfigError`. So an import-time Consumer default needs no ``try``:

>>> import blasius
>>> blasius.default_provider(blasius.dense_lp64, name="accelerate")
status.ok
>>> blasius.explain(blasius.field.provider, blasius.dense_lp64).value
'accelerate'

The request is recorded; the Slot resolves at its first BLAS call, and on macOS
that opens Accelerate:

>>> # skip: Accelerate exists only on macOS; elsewhere the Slot falls back.
>>> blasius.get_slot_info(blasius.dense_lp64).provider_name  # doctest: +SKIP
'accelerate'

The locating helpers are the contract for Consumers that link libblasius:

``get_cmake_dir()``
    The BLASius CMake package; put it on ``CMAKE_PREFIX_PATH`` (or pass it as
    ``BLASius_DIR``) and ``find_package(BLASius)``.
``get_include_dir()``
    The C and C++ headers (``#include <blasius/blasius.h>``).
``get_lib_dir()``
    The directory holding libblasius, for ``-L`` and the rpath.
``get_library()``
    The absolute path of the one real libblasius (``libblasius.so.0.N`` /
    ``libblasius.0.N.dylib``), the preferred link input.
``get_pkgconfig_dir()``
    The pkg-config files (``blasius.pc`` and the standard-name libraries'
    ``blasius-compat.pc``, ``blasius-compat64.pc``, ``blasius-override.pc`` and,
    on Linux, ``blasius-fortran.pc`` and ``blasius-fortran64.pc``); put it on
    ``PKG_CONFIG_PATH`` for ``pkg-config`` or meson's ``dependency('blasius')``.

Link with ``get_library()`` (or ``-L<get_lib_dir()> -lblasius``) plus an rpath
to ``get_lib_dir()``. A Consumer wheel uses ``blasius_wheel_rpath`` from the
CMake package (or, built with meson, an ``install_rpath`` to the same directory)
and excludes libblasius when repairing its wheel.
"""

from __future__ import annotations

import importlib.metadata
import importlib.util
import logging
from pathlib import Path

from ._blasius import (
    LAPACK_INFO_UNSERVED,
    __version__,
    backend,
    binding,
    build_info,
    bypass,
    caller,
    cblas,
    control_kind,
    coverage,
    default_adapter_pin_libs,
    default_auto_order,
    default_baseline,
    default_fortran_unserved,
    default_load,
    default_log,
    default_log_sink,
    default_nancheck,
    default_on_missing,
    default_preload,
    default_provider,
    default_row_major,
    default_sparse_on_missing,
    default_threads,
    dense_all,
    dense_ilp64,
    dense_lp64,
    explain,
    field,
    fortran_returns,
    fortran_unserved,
    get_build_info,
    get_bypasses,
    get_coverage,
    get_effective_num_threads,
    get_num_threads,
    get_route,
    get_slot_info,
    isolation_report,
    lapack_info_is_blasius,
    lapack_info_status,
    lapacke,
    load,
    log_event,
    log_level,
    log_record,
    load_all,
    lookup,
    lookup_named,
    lookup_raw,
    nancheck,
    omp,
    on_missing,
    preload,
    provenance,
    provider_spec,
    route,
    routine_route,
    row_major,
    scan_bypasses,
    set_adapter_pin_libs,
    set_auto_order,
    set_baseline,
    set_config_file,
    set_config_text,
    set_fortran_unserved,
    set_load,
    set_log,
    set_log_sink,
    set_nancheck,
    set_num_threads,
    set_on_missing,
    set_preload,
    set_provider,
    set_row_major,
    set_sparse_on_missing,
    set_threads,
    shadow_reason,
    shadowed,
    slot,
    slot_info,
    slot_status,
    source,
    sparse_all,
    sparse_ilp64,
    sparse_lp64,
    sparse_on_missing,
    status,
    status_string,
    thread_control,
    threading,
    width,
)
from ._blasius import _set_discovery_dir
from ._errors import ConfigError
from ._layout import LIBRARY as _LIBRARY
from ._tpc_hook import install as _install_threadpoolctl

__all__ = [
    "LAPACK_INFO_UNSERVED",
    "ConfigError",
    "__version__",
    "backend",
    "binding",
    "build_info",
    "bypass",
    "caller",
    "cblas",
    "control_kind",
    "coverage",
    "default_adapter_pin_libs",
    "default_auto_order",
    "default_baseline",
    "default_fortran_unserved",
    "default_load",
    "default_log",
    "default_log_sink",
    "default_nancheck",
    "default_on_missing",
    "default_preload",
    "default_provider",
    "default_row_major",
    "default_sparse_on_missing",
    "default_threads",
    "dense_all",
    "dense_ilp64",
    "dense_lp64",
    "explain",
    "field",
    "fortran_returns",
    "fortran_unserved",
    "get_build_info",
    "get_bypasses",
    "get_cmake_dir",
    "get_coverage",
    "get_effective_num_threads",
    "get_include_dir",
    "get_lib_dir",
    "get_library",
    "get_pkgconfig_dir",
    "get_num_threads",
    "get_route",
    "get_slot_info",
    "isolation_report",
    "lapack_info_is_blasius",
    "lapack_info_status",
    "lapacke",
    "load",
    "load_all",
    "log_event",
    "log_level",
    "log_record",
    "lookup",
    "lookup_named",
    "lookup_raw",
    "nancheck",
    "omp",
    "on_missing",
    "preload",
    "provenance",
    "provider_spec",
    "route",
    "routine_route",
    "row_major",
    "scan_bypasses",
    "set_adapter_pin_libs",
    "set_auto_order",
    "set_baseline",
    "set_config_file",
    "set_config_text",
    "set_fortran_unserved",
    "set_load",
    "set_log",
    "set_log_sink",
    "set_nancheck",
    "set_num_threads",
    "set_on_missing",
    "set_preload",
    "set_provider",
    "set_row_major",
    "set_sparse_on_missing",
    "set_threads",
    "shadow_reason",
    "shadowed",
    "slot",
    "slot_info",
    "slot_status",
    "source",
    "sparse_all",
    "sparse_ilp64",
    "sparse_lp64",
    "sparse_on_missing",
    "status",
    "status_string",
    "thread_control",
    "threading",
    "width",
]

_ROOT = Path(__file__).resolve().parent


def get_cmake_dir() -> str:
    """The directory holding ``BLASiusConfig.cmake``.

    >>> import os, blasius
    >>> os.path.isfile(os.path.join(blasius.get_cmake_dir(), "BLASiusConfig.cmake"))
    True
    """
    return str(_ROOT / "lib" / "cmake" / "BLASius")


def get_include_dir() -> str:
    """The include directory (it holds ``blasius/blasius.h``).

    >>> import os, blasius
    >>> os.path.isfile(os.path.join(blasius.get_include_dir(), "blasius", "blasius.h"))
    True
    """
    return str(_ROOT / "include")


def get_lib_dir() -> str:
    """The directory holding libblasius and its ``-lblasius`` linker-name shim."""
    return str(_ROOT / "lib")


def get_library() -> str:
    """The absolute path of the versioned libblasius file.

    >>> import os, blasius
    >>> path = blasius.get_library()
    >>> os.path.dirname(path) == blasius.get_lib_dir(), os.path.basename(path).startswith("libblasius.")
    (True, True)
    """
    return str(_ROOT / "lib" / _LIBRARY)


def get_pkgconfig_dir() -> str:
    """The directory holding ``blasius.pc`` and the other pkg-config files.

    Put it on ``PKG_CONFIG_PATH``, and ``pkg-config --cflags --libs blasius``
    (or meson's ``dependency('blasius')``) gives the include and library
    directories of this package. The files name their prefix relative to their
    own directory (``${pcfiledir}``), so they need no rewrite at install time.

    >>> import os, blasius
    >>> os.path.isfile(os.path.join(blasius.get_pkgconfig_dir(), "blasius.pc"))
    True
    """
    return str(_ROOT / "lib" / "pkgconfig")


def _provider_lib_dirs() -> list[tuple[str, str, str]]:
    """Where pip installed the libraries of provider words, as (word, width, absolute lib dir):
    the scipy-openblas32 (``"lp64"``) and scipy-openblas64 (``"ilp64"``) wheels and oneMKL, which
    serves both widths. Located without importing or opening anything."""
    found = []
    for package, w in (("scipy_openblas32", "lp64"), ("scipy_openblas64", "ilp64")):
        try:
            spec = importlib.util.find_spec(package)
        except (ImportError, ValueError):
            continue
        for location in (spec.submodule_search_locations or ()) if spec is not None else ():
            lib_dir = Path(location) / "lib"
            if lib_dir.is_dir():
                found.append(("scipy-openblas", w, str(lib_dir.resolve())))
                break
    # The mkl wheel has no package to look for. pip puts its libraries in the lib directory of a
    # virtual environment, of ~/.local or of the environment below this one, so ask its metadata.
    try:
        files = importlib.metadata.files("mkl") or []
    except importlib.metadata.PackageNotFoundError:
        files = []
    for file in files:
        if file.name.startswith("libmkl_rt.so"):
            lib_dir = Path(file.locate()).parent.resolve()
            found += [("mkl", w, str(lib_dir)) for w in ("lp64", "ilp64")]
            break
    return found


def _hand_in_provider_lib_dirs() -> None:
    """Give provider discovery those lib dirs, so ``scipy-openblas`` and ``mkl`` can be named by
    word. A library found this way serves only when something names it (ADR 0007). The ``blasius``
    console script hands the same dirs to the command (``blasius._command``)."""
    for word, w, lib_dir in _provider_lib_dirs():
        _set_discovery_dir(word, width.lp64 if w == "lp64" else width.ilp64, lib_dir)


_LOGGER = logging.getLogger("blasius")
_LEVELS = {
    log_level.error: logging.ERROR,
    log_level.warning: logging.WARNING,
    log_level.info: logging.INFO,
    log_level.debug: logging.DEBUG,
}


def _forward(record: log_record) -> None:
    """The Consumer default sink: one record to ``logging.getLogger("blasius")``.

    Called from whichever thread logged, with the GIL held, by the extension
    module, which drops anything this raises (a failing handler is reported by
    :mod:`logging` itself). The record's fields ride along as ``extra``:
    ``blasius_event`` and ``blasius_slot`` (the member names, ``"provider_substituted"``
    and ``"dense_lp64"``; ``None`` for no Slot), ``blasius_routine``,
    ``blasius_provider`` and ``blasius_baseline`` (``None`` when absent).
    """
    level = _LEVELS.get(record.level, logging.WARNING)
    if not _LOGGER.isEnabledFor(level):
        return
    _LOGGER.log(
        level,
        record.message,
        extra={
            "blasius_event": record.event.name,
            "blasius_slot": None if record.slot is None else record.slot.name,
            "blasius_routine": record.routine,
            "blasius_provider": record.provider,
            "blasius_baseline": record.baseline,
        },
    )


# A Consumer default, so an application's set_log_sink(...) replaces it, and
# set_log_sink(None) brings it back. It uses logging, not warnings, and reads no
# configuration.
default_log_sink(_forward)

# Sets discovery dirs only: the import reads no configuration,
# so set_config_file / set_config_text work until the first BLAS call.
_hand_in_provider_lib_dirs()

# threadpoolctl lists libblasius. threadpoolctl is never imported here: the
# controller registers when it is already loaded, or right after it is first imported.
_install_threadpoolctl()
