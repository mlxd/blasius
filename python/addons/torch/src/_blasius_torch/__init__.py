# SPDX-License-Identifier: Apache-2.0
"""PyTorch behind ``import blasius.dropin``. Not an interface: nothing here is for programs to import.

:mod:`blasius.dropin` finds this package through its entry point and calls :func:`before` when the
program imports ``torch``. See ``docs/DROP_IN.md``, "PyTorch".
"""

from __future__ import annotations

import ctypes
import logging
import os

import blasius

__all__ = ["before"]

_LIBRARY = os.path.join(os.path.dirname(os.path.abspath(__file__)), "libblasius_torch.so")


def _is_wanted() -> bool:
    """Whether BLASius serves PyTorch in this process: the default, and all there is to it.

    Yes when the user has named a provider for the LP64 Slot of dense, in the program, the environment
    or ``blasius.toml``. Otherwise PyTorch keeps the oneMKL it is built with: the Shipped baseline is
    several times slower for the calls that PyTorch makes from its own OpenMP threads. A library's
    preference (``default_provider``) is not the user's request.

    Asking reads the environment and the configuration file, so ``set_config_file`` and
    ``set_config_text`` have to come before ``import torch``.
    """
    named_by = blasius.explain(blasius.field.provider, blasius.dense_lp64).source
    return named_by in (blasius.source.application, blasius.source.env, blasius.source.file)


def before() -> None:
    """Called just before PyTorch is loaded, which binds its BLAS and LAPACK calls for good.

    The loader looks in the global scope before it looks in PyTorch's own libraries, and takes the
    first definition there.
    """
    log = logging.getLogger("blasius")
    if hasattr(ctypes.CDLL(None), "dgemm_"):
        # oneMKL puts its plain names there at its first call. Nothing can take them out again.
        log.warning("PyTorch will call a BLAS that is in the process already, neither its own nor through BLASius, "
                    "and won't follow a Swap. oneMKL causes this once it has been used: import torch before "
                    "NumPy and SciPy")
    if _is_wanted():
        ctypes.CDLL(_LIBRARY, mode=os.RTLD_NOW | os.RTLD_GLOBAL)  # ctypes never closes a library
    else:
        log.info("PyTorch keeps its own BLAS and LAPACK: no provider is named for dense.lp64")
