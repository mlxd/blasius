#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Check (or fix) the formatting of BLASius's own C/C++ sources.

The file set is every tracked C/C++ file under the source directories below,
less what .clang-format-ignore lists (ext/, docs/research/, generator output).
clang-format must be the version pinned in tools/ci/requirements-dev.txt.

    run_clang_format.py --clang-format PATH          # lint.format: --dry-run --Werror
    run_clang_format.py --clang-format PATH --fix    # reformat in place (-i)
"""

import argparse
import fnmatch
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REQUIREMENTS = Path(__file__).resolve().with_name("requirements-dev.txt")
DIRS = ("src", "include", "tests", "python", "examples", "presets")
SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp"}


def pinned_version() -> str:
    m = re.search(r"^clang-format==(\S+)", REQUIREMENTS.read_text(), re.M)
    if not m:
        sys.exit(f"run_clang_format: no clang-format pin in {REQUIREMENTS}")
    return m.group(1)


def ignore_patterns() -> list:
    lines = (ROOT / ".clang-format-ignore").read_text().splitlines()
    return [ln.strip() for ln in lines if ln.strip() and not ln.lstrip().startswith("#")]


def ignored(rel: str, patterns: list) -> bool:
    # clang-format applies .clang-format-ignore itself; this mirrors it so the
    # file count is honest. fnmatch's `*` already crosses `/`, so `**` is `*`.
    return any(fnmatch.fnmatchcase(rel, p.replace("**", "*")) for p in patterns)


def sources() -> list:
    out = subprocess.run(["git", "ls-files", "-z", "--", *DIRS], cwd=ROOT, check=True,
                         capture_output=True).stdout.decode()
    patterns = ignore_patterns()
    return sorted(f for f in out.split("\0")
                  if f and Path(f).suffix in SUFFIXES and not ignored(f, patterns))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--clang-format", required=True)
    ap.add_argument("--fix", action="store_true", help="reformat in place instead of checking")
    args = ap.parse_args()

    want = pinned_version()
    got = subprocess.run([args.clang_format, "--version"], check=True, capture_output=True,
                         text=True).stdout
    if not re.search(rf"\bversion {re.escape(want)}\b", got):
        print(f"run_clang_format: {args.clang_format} is not the pinned {want}: {got.strip()}\n"
              "Run: /usr/bin/python3 tools/ci/bootstrap.py", file=sys.stderr)
        return 2

    files = sources()
    mode = ["-i"] if args.fix else ["--dry-run", "--Werror"]
    rc = subprocess.run([args.clang_format, *mode, *files], cwd=ROOT).returncode
    verb = "formatted" if args.fix else ("FAILED" if rc else "clean")
    print(f"run_clang_format: clang-format {want}, {len(files)} files, {verb}")
    return 1 if rc else 0


if __name__ == "__main__":
    sys.exit(main())
