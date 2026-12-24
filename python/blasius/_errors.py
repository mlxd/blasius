# SPDX-License-Identifier: Apache-2.0
"""The one exception the bindings raise."""

from __future__ import annotations


class ConfigError(ValueError):
    """Invalid input to a BLASius call.

    Raised only for the three invalid-input statuses: ``incomplete_identity``,
    ``unknown_key`` and ``bad_value``. Every other status (``already_resolved``,
    ``library_not_found``, ...) is returned as a :class:`blasius.status`, so a
    Consumer default made at import needs no ``try``.

    ``status`` holds the :class:`blasius.status`.

    >>> import blasius
    >>> try:
    ...     blasius.provider_spec.parse("mkl,colour=blue")
    ... except blasius.ConfigError as e:
    ...     print(e.status)
    status.unknown_key
    """

    def __init__(self, message: str, status: object) -> None:
        super().__init__(message)
        self.status = status
