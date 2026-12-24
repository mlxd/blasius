# SPDX-License-Identifier: Apache-2.0
"""cibuildwheel's audit-command for the `blasius` abi3 wheel (pyproject.toml).

`abi3audit --strict <wheel>` reads every `*.so` in the wheel as a shared
object, so it fails on the `-lblasius` linker-name shims (`libblasius.so`,
`libblasius_override.so`), which are GNU linker scripts by design
(docs/findings/linker-name.md). The abi3 claim is about the Python extension modules, so this
runs `abi3audit --strict` on exactly those: every `*.abi3.so` in the wheel,
held to the abi3 version in the wheel's tag (cp312: 3.12). A bare module has no
tag of its own, hence --assume-minimum-abi3. libblasius and the Shipped
baseline don't link libpython at all.

    python tests/wheels/abi3_audit.py <wheel>

Standard library plus abi3audit (cibuildwheel's audit-requires).
"""

import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path


def main() -> int:
    wheel = Path(sys.argv[1])
    tag = re.search(r"-cp3(\d+)-abi3-", wheel.name)
    if not tag:
        print(f"abi3_audit: {wheel.name} is not a cp3X-abi3 wheel", file=sys.stderr)
        return 1
    abi3 = f"3.{tag.group(1)}"
    with zipfile.ZipFile(wheel) as zf, tempfile.TemporaryDirectory() as tmp:
        modules = [n for n in zf.namelist() if n.endswith(".abi3.so")]
        if not modules:
            print(f"abi3_audit: {wheel.name} has no *.abi3.so extension module", file=sys.stderr)
            return 1
        paths = [zf.extract(n, tmp) for n in modules]
        print(f"abi3_audit: {wheel.name}: {', '.join(modules)} against abi3 {abi3}", flush=True)
        return subprocess.call(["abi3audit", "--strict", "--summary", "--assume-minimum-abi3", abi3, *paths])


if __name__ == "__main__":
    sys.exit(main())
