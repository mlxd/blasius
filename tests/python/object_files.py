# SPDX-License-Identifier: Apache-2.0
"""What the wheel checks read from shared objects and from the running process.

One function per question, answered with readelf and /proc/self/maps on Linux,
and with otool, nm and dyld's image list on macOS. The tests import it, and so
do the probe programs they start in a wheel's venv (PROBE_PRELUDE). Standard
library only.
"""

from __future__ import annotations

import ctypes
import re
import subprocess
import sys
from pathlib import Path

DARWIN = sys.platform == "darwin"
# The text a `python -c` probe starts with, so that it can import this module.
PROBE_PRELUDE = f"import sys; sys.path.append({str(Path(__file__).resolve().parent)!r})\n"
# $ORIGIN of ELF, as Mach-O spells it.
ORIGIN = "@loader_path" if DARWIN else "$ORIGIN"


def mapped() -> list[str]:
    """The files mapped into this process (macOS: the images dyld has loaded), sorted."""
    if DARWIN:
        dyld = ctypes.CDLL(None)
        dyld._dyld_get_image_name.restype = ctypes.c_char_p
        names = (dyld._dyld_get_image_name(i) for i in range(dyld._dyld_image_count()))
        return sorted({n.decode() for n in names if n})
    with open("/proc/self/maps") as f:
        return sorted({line[line.find("/"):].strip() for line in f if "/" in line})


def _out(*cmd: str) -> str:
    return subprocess.run([str(c) for c in cmd], stdout=subprocess.PIPE, text=True, check=True).stdout


def needed(path: Path | str, readelf: str = "readelf") -> list[str]:
    """The libraries `path` loads: DT_NEEDED, or the install names without
    `@rpath/` and without the system's own (/usr/lib, /System)."""
    if not DARWIN:
        return re.findall(r"\(NEEDED\)\s+Shared library: \[([^]]+)\]", _out(readelf, "-dW", path))
    names = re.findall(r"^\s+(\S+) \(compatibility", _out("otool", "-L", path), re.M)
    own = re.findall(r"^(?!.*:$)(\S+)$", _out("otool", "-D", path), re.M)
    return [n.removeprefix("@rpath/") for n in names if n not in own and not n.startswith(("/usr/lib/", "/System/"))]


def search_paths(path: Path | str, readelf: str = "readelf") -> list[str]:
    """The entries of DT_RUNPATH or DT_RPATH, or of the LC_RPATH commands, in order."""
    if not DARWIN:
        found = re.findall(r"\((?:RUNPATH|RPATH)\)\s+Library r(?:un)?path: \[([^]]+)\]", _out(readelf, "-dW", path))
        return [entry for value in found for entry in value.split(":")]
    return re.findall(r"cmd LC_RPATH\n\s+cmdsize \d+\n\s+path (.+) \(offset", _out("otool", "-l", path))


def symbols(path: Path | str, readelf: str = "readelf") -> tuple[set[str], set[str]]:
    """The C names of the external symbols of `path`: (defined, undefined)."""
    if DARWIN:
        def names(flag: str) -> set[str]:
            return {line.split()[-1].removeprefix("_") for line in _out("nm", flag, path).splitlines() if line.split()}
        return names("-gU"), names("-gu")
    rows = [line.split() for line in _out(readelf, "--dyn-syms", "-W", path).splitlines()]
    named = [(r[6], r[7].split("@")[0]) for r in rows if len(r) >= 8 and r[0].rstrip(":").isdigit()]
    return {n for ndx, n in named if ndx != "UND"}, {n for ndx, n in named if ndx == "UND"}
