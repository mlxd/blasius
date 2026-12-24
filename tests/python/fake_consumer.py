# SPDX-License-Identifier: Apache-2.0
"""A Consumer module for bindings_check.py: it makes its Consumer defaults at
import, as the migration guide tells a Consumer to, and BLASius's explain()
must name this module and file as their caller."""

import blasius

# At import, before any BLAS call; no `try`: a late default is a returned status.
PROVIDER_STATUS = blasius.default_provider(blasius.dense_lp64, name="openblas")
NANCHECK_STATUS = blasius.default_nancheck(blasius.nancheck.off)


def prefer_fast_row_major():
    """A request made from this module's code, whoever calls it."""
    return blasius.default_row_major(blasius.row_major.fast)


def set_log_level(level):
    return blasius.set_log(level)
