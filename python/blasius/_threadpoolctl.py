# SPDX-License-Identifier: Apache-2.0
"""The threadpoolctl controller for libblasius.

`threadpoolctl <https://github.com/joblib/threadpoolctl>`_ (BSD-3-Clause) finds
BLAS libraries by their file name and reads or caps their thread count; tools
such as scikit-learn use it to keep BLAS from oversubscribing. It does not know
BLASius, so this module registers a controller for ``libblasius``.

``import blasius`` never imports threadpoolctl and never imports this module
directly: ``blasius._tpc_hook`` imports it once threadpoolctl is in
:data:`sys.modules`, at once if it is already loaded and otherwise right after
something first imports threadpoolctl. A program that never uses threadpoolctl
pays nothing, and ``import blasius`` works without it. Importing this module
registers the controller, once.

What the controller reports and does:

``filename_prefixes = ("libblasius.",)``
    The dot is load-bearing. The bare ``libblasius`` also matches the Shipped
    baseline file (``libblasius_openblas_lp64.so``), which has none of the
    symbols a controller needs, and makes ``threadpool_info()`` and
    ``threadpool_limits()`` raise on threadpoolctl 3.7.0 and later.
``user_api = "blas"``, ``internal_api = "blasius"``
    One entry, whatever provider BLASius serves.
``set_num_threads(n)``
    :func:`blasius.set_num_threads`: the Application override of ``threads``,
    one requested count delivered on every thread that calls through BLASius.
``get_num_threads()``
    :func:`blasius.get_effective_num_threads`: the requested count, or when
    nothing was requested the Active provider's own count as the calling thread
    sees it, or with no provider loaded the physical cores. Never 0, because
    ``threadpool_limits`` restores what ``get`` returned and ``set(0)`` means
    "physical cores". The restore turns "nothing requested" into a request of
    that same number, by design.
``get_version()``
    The BLASius version; it never raises.
``thread_limit_scope``
    threadpoolctl 3.7.0 and later measure it by setting a count on one thread
    and reading it on another; BLASius's count is one per process, so it reports
    ``"process"``.

Accepted and documented (docs/CONFIGURATION.md): an MKL that BLASius opened also
appears under threadpoolctl's own MKL controller, so the same pool is listed
twice, and both entries report the count BLASius delivered. With free-threaded
Python the last writer wins; there is no controlling-thread guard.
"""

from __future__ import annotations

import ctypes
import threading

import threadpoolctl

import blasius

__all__ = ["BlasiusController"]


class BlasiusController(threadpoolctl.LibController):
    """The threadpoolctl controller of libblasius; see the module documentation."""

    user_api = "blas"
    internal_api = "blasius"
    # The dot keeps the Shipped baseline file (libblasius_openblas_lp64.so) out.
    filename_prefixes = ("libblasius.",)
    check_symbols = ("blasius_set_num_threads", "blasius_get_num_threads")

    def get_num_threads(self) -> int:
        return blasius.get_effective_num_threads()

    def set_num_threads(self, num_threads: int) -> None:
        # The status says whether a provider could be controlled; the count is recorded either way.
        blasius.set_num_threads(num_threads)

    def get_version(self) -> str | None:
        try:
            version = getattr(self.dynlib, "blasius_version", None)
            if version is None:
                return None
            version.restype = ctypes.c_char_p
            text = version()
            return None if text is None else text.decode()
        except Exception:  # threadpool_info() must never raise because of this entry
            return None


_LOCK = threading.Lock()
_registered = False


def register() -> None:
    """Register :class:`BlasiusController` with threadpoolctl, once."""
    global _registered
    with _LOCK:
        if _registered:
            return
        _registered = True
        threadpoolctl.register(BlasiusController)


register()
