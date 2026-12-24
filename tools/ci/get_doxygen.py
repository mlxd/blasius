#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Put the pinned Doxygen release into a folder, for machines whose own is too old.

The documentation needs Doxygen 1.14 or newer (cmake/Docs.cmake); Ubuntu 24.04 has 1.9.8. Read the
Docs (.readthedocs.yaml) and the test jobs (.github/workflows/tests.yml) run

    python3 tools/ci/get_doxygen.py <folder on PATH>

Upstream publishes a Linux binary for x86_64 only. Standard library only.
"""

import argparse
import hashlib
import io
import platform
import sys
import tarfile
import urllib.request
from pathlib import Path

VERSION = "1.18.0"
SHA256 = "14fa81bdc34171edb5f1f02b1d60e74802f0439b77fa44e592565d517d72df90"
URL = (f"https://github.com/doxygen/doxygen/releases/download/Release_{VERSION.replace('.', '_')}/"
       f"doxygen-{VERSION}.linux.bin.tar.gz")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("folder", type=Path, help="where to put the program doxygen")
    folder = parser.parse_args().folder
    if (sys.platform, platform.machine()) != ("linux", "x86_64"):
        raise SystemExit(f"no Doxygen {VERSION} binary for {sys.platform}-{platform.machine()}")
    with urllib.request.urlopen(URL, timeout=120) as reply:
        archive = reply.read()
    if hashlib.sha256(archive).hexdigest() != SHA256:
        raise SystemExit(f"{URL} does not match the pinned SHA-256 {SHA256}")
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        program = tar.extractfile(f"doxygen-{VERSION}/bin/doxygen").read()
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "doxygen").write_bytes(program)
    (folder / "doxygen").chmod(0o755)
    print(f"Doxygen {VERSION} in {folder}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
