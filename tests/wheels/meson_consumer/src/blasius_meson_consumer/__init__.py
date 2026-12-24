# SPDX-License-Identifier: Apache-2.0
"""Test-only meson-python Consumer of the `blasius` wheel (tests/wheels/wheels_check.py).

``import blasius`` comes first: it loads libblasius, and the extension below
then binds to that instance by SONAME.
"""

import blasius  # noqa: F401  (loads libblasius before the extension)

from ._core import ddot, library, version

__all__ = ["ddot", "library", "version"]
