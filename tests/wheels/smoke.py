# SPDX-License-Identifier: Apache-2.0
"""cibuildwheel's test-command for the `blasius` wheel (pyproject.toml).

Runs with pytest in a fresh environment with the repaired wheel installed: the
package imports, `__version__` matches the library, a free-threaded build keeps
the GIL off, and a BLAS call through libblasius loads the Shipped baseline from
the wheel and gives the right answer at both index widths. The test-command
runs it with -s: wheels_check.py reads the lines it prints from the
cibuildwheel log.

    python -I -B -m pytest -s tests/wheels/smoke.py
"""

import ctypes
import sys
import sysconfig
import warnings

import pytest

warnings.simplefilter("error")  # a free-threaded module re-enabling the GIL warns

import blasius  # noqa: E402

LIB = ctypes.CDLL(blasius.get_library())


def test_version_matches_library():
    LIB.blasius_version.restype = ctypes.c_char_p
    version = LIB.blasius_version().decode()
    assert version == blasius.__version__, f"blasius_version() {version} != __version__ {blasius.__version__}"
    print(f"blasius {version} from {blasius.get_library()}: OK")


@pytest.mark.skipif(not sysconfig.get_config_var("Py_GIL_DISABLED"), reason="not a free-threaded build")
def test_gil_stays_disabled():
    assert not sys._is_gil_enabled(), "the GIL is enabled after import blasius"
    print("free-threaded: the GIL stays disabled")


@pytest.mark.parametrize(("name", "int_t"), [("blasius_cblas_ddot", ctypes.c_int32),
                                             ("blasius_cblas_ddot_64", ctypes.c_int64)])
def test_ddot(name, int_t):
    x = (ctypes.c_double * 3)(1.0, 2.0, 3.0)
    y = (ctypes.c_double * 3)(4.0, 5.0, 6.0)
    fn = getattr(LIB, name)
    fn.restype = ctypes.c_double
    fn.argtypes = [int_t, ctypes.c_void_p, int_t, ctypes.c_void_p, int_t]
    dot = fn(3, x, 1, y, 1)
    assert dot == 32.0, f"{name} gave {dot}, expected 32"
    print(f"{name}: 32")
