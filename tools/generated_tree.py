# SPDX-License-Identifier: Apache-2.0
"""Where the generators of the build's sources write.

CMake generates these files into <build>/generated, a tree laid out like the
source tree (tools/generate_sources.py). A generator that reads another's output
reads it from the same tree.
"""

from __future__ import annotations

from pathlib import Path


def add_argument(parser) -> None:
    """Add --out DIR to an argparse parser."""
    parser.add_argument("--out", type=Path, required=True, metavar="DIR",
                        help="the tree to write into, laid out like the source tree")


def write(path: Path, text: str) -> None:
    """Write `text` to `path`, with its directory; the same bytes on every platform."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(text.encode())
