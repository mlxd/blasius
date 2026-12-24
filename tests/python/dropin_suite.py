# SPDX-License-Identifier: Apache-2.0
"""A pytest plugin: run a test suite on BLASius (`-p dropin_suite`).

pytest loads a `-p` plugin before any test module, so blasius.dropin comes before NumPy. At the
end it writes the path of each dense Slot's Active provider to $BLASIUS_DROPIN_REPORT, so
wheel_check.py can tell that the suite was served by the provider it asked for.
"""

import json
import os
from pathlib import Path

import blasius
import blasius.dropin  # noqa: F401


def pytest_sessionfinish() -> None:
    slots = {"lp64": blasius.get_slot_info(blasius.dense_lp64), "ilp64": blasius.get_slot_info(blasius.dense_ilp64)}
    Path(os.environ["BLASIUS_DROPIN_REPORT"]).write_text(
        json.dumps({width: info.library_path if info.active else "" for width, info in slots.items()}))
