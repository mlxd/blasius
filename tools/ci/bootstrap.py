#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Create or update the repo tooling venv from tools/ci/requirements-dev.txt.

Standard library only, so it runs with a bare system interpreter:

    /usr/bin/python3 tools/ci/bootstrap.py [--venv PATH]

The default venv is <repo>/.venv (gitignored). Re-running upgrades the venv to
the pinned versions in place.
"""

import argparse
import subprocess
import sys
import venv
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REQUIREMENTS = Path(__file__).resolve().with_name("requirements-dev.txt")


def pinned(name: str) -> str:
    """The `name==version` pin of requirements-dev.txt.

    The one reader of a pin that the tests also install outside the tooling
    venv: pytest, into a wheel's test venv or cibuildwheel's test environment.
    """
    for line in REQUIREMENTS.read_text().splitlines():
        if line.split("==", 1)[0].strip() == name and "==" in line:
            return line.strip()
    raise LookupError(f"{REQUIREMENTS} does not pin {name}")


def wheelhouse(dest: Path, name: str = "pytest", python: str = sys.executable) -> str:
    """Fetch the pinned `name` and its dependencies into `dest`, once.

    The tests that run pytest outside the tooling venv (a wheel's test venv, a
    free-threaded interpreter's, cibuildwheel's test environment) install it
    from here with `pip install --no-index --find-links <dest> <pin>`, so each
    of those venvs installs offline and only this fetch uses the network: once
    per build directory, reused while the pin is unchanged (a stamp file names
    it). pytest and its dependencies are pure Python, so the one set serves
    every interpreter. A dependency that requirements-dev.txt pins comes at that
    pin (meson-python needs meson), so names fetched into one `dest` agree.
    Returns the pin; raises CalledProcessError when the fetch fails (offline
    with an empty pip cache).
    """
    pin = pinned(name)
    stamp = dest / f"{pin}.fetched"
    if not stamp.exists():
        dest.mkdir(parents=True, exist_ok=True)
        # Not requirements-dev.txt itself: pip would download what its nested -r names.
        constraints = dest / "constraints.txt"
        constraints.write_text("".join(f"{line}\n" for line in REQUIREMENTS.read_text().splitlines()
                                       if "==" in line and not line.startswith("#")))
        subprocess.check_call([python, "-m", "pip", "download", "--quiet", "--disable-pip-version-check",
                               "--only-binary=:all:", "--constraint", str(constraints), "--dest", str(dest), pin])
        stamp.write_text(pin + "\n")
    return pin


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--venv", type=Path, default=ROOT / ".venv",
                    help="venv location (default: <repo>/.venv)")
    args = ap.parse_args()

    venv_dir = args.venv.resolve()
    if not (venv_dir / "pyvenv.cfg").exists():
        print(f"bootstrap: creating {venv_dir}")
        venv.EnvBuilder(with_pip=True).create(venv_dir)
    else:
        print(f"bootstrap: updating {venv_dir}")

    py = venv_dir / ("Scripts/python.exe" if sys.platform == "win32" else "bin/python")
    subprocess.check_call([str(py), "-m", "pip", "install", "--upgrade",
                           "-r", str(REQUIREMENTS)])
    print(f"bootstrap: done; tools in {py.parent}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
