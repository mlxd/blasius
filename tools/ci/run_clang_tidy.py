#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Run clang-tidy over local sources only (src/, include/ and the build's generated/).

Reads the compile database in BUILD_DIR, keeps entries under <repo>/src and
<repo>/include, and runs the venv clang-tidy on them. It also fails on any
NOLINT there that does not name its check and give a reason, and on any public
header that src/lint/public_headers.{c,cpp} do not include (no library source
includes blasius.hpp, so clang-tidy would never see it). Third-party code
(_deps, ext) is never analysed; headers from there are excluded through
ExcludeHeaderFilterRegex in .clang-tidy. A file whose clang-tidy was killed or
failed without saying why was not analysed, so it fails too.

    run_clang_tidy.py --clang-tidy PATH --build-dir DIR [--jobs N]

N defaults to CMAKE_BUILD_PARALLEL_LEVEL, else 8. A job can take 1.5 GB.
"""

import argparse
import json
import os
import re
import signal
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LOCAL = [ROOT / "src", ROOT / "include"]  # and BUILD_DIR/generated, which main() adds
# .clang-tidy's ExcludeHeaderFilterRegex without the build directories, which hold the generated
# headers. local_diagnostics() drops what other headers there report.
EXCLUDE_HEADERS = "(/_deps/|/ext/|/isolation/tests/prototype/)"
# The research prototype walker, copied verbatim as the isolation tests'
# oracle; .clang-tidy's ExcludeHeaderFilterRegex leaves it out too.
ORACLE = ROOT / "src" / "isolation" / "tests" / "prototype"


def is_local(path: Path) -> bool:
    return any(d == path or d in path.parents for d in LOCAL)


# The units that include every public header: no library
# source includes blasius.hpp, redirect.h or register_provider.h.
PUBLIC = ROOT / "include" / "blasius"
HEADER_TUS = [ROOT / "src" / "lint" / "public_headers.c",
              ROOT / "src" / "lint" / "public_headers.cpp"]
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"]blasius/([^>"]+)[>"]', re.M)


def unlisted_headers(generated: Path) -> list:
    """Public headers that no unit in HEADER_TUS includes.

    lint.clang-tidy only reaches a header through a translation unit in the
    compile database, so a header missing from these units is never analysed.
    Subdirectories count too. The .inc tables are not standalone headers; the
    headers that use them pull them in.
    """
    listed = set()
    for tu in HEADER_TUS:
        listed.update(INCLUDE_RE.findall(tu.read_text()))
    return [f"include/blasius/{h.relative_to(d).as_posix()}: public header not included by "
            f"{' or '.join(t.name for t in HEADER_TUS)}"
            for d in (PUBLIC, generated / "include" / "blasius") for h in sorted(d.rglob("*"))
            if h.suffix in (".h", ".hpp") and h.relative_to(d).as_posix() not in listed]


NOLINT_RE = re.compile(r"NOLINT\w*")
NOLINT_OK = re.compile(r"NOLINT(?:NEXTLINE|BEGIN)?\([^)]+\): \S|NOLINTEND\([^)]+\)")


def bare_nolints() -> list:
    """NOLINT comments that do not name a check and give a reason.

    The rule (docs/DEVELOPMENT.md): NOLINT(<check>): <reason> on the same
    line, likewise NOLINTNEXTLINE and NOLINTBEGIN; NOLINTEND names its checks.
    """
    out = []
    for d in LOCAL:
        for f in sorted(d.rglob("*")):
            if f.suffix not in (".c", ".cc", ".cpp", ".h", ".hpp", ".inc") or not f.is_file():
                continue
            for n, line in enumerate(f.read_text(errors="replace").splitlines(), 1):
                for m in NOLINT_RE.finditer(line):
                    if not NOLINT_OK.match(line, m.start()):
                        out.append(f"{f}:{n}: NOLINT without a check and a reason: {line.strip()}")
    return out


DIAG_RE = re.compile(r"^(/[^:\n]+):\d+:\d+: (?:error|warning): ", re.M)


def local_diagnostics(text: str) -> list:
    """Diagnostic blocks whose primary location is local code.

    Static-analyzer findings can be reported inside third-party headers
    (e.g. Catch2 macros) regardless of header filters, so drop them here.
    """
    marks = list(DIAG_RE.finditer(text))
    out = []
    for i, m in enumerate(marks):
        end = marks[i + 1].start() if i + 1 < len(marks) else len(text)
        path = Path(m.group(1))
        if is_local(path) and ORACLE not in path.parents:
            out.append(text[m.start():end])
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--clang-tidy", required=True)
    ap.add_argument("--build-dir", required=True, type=Path)
    ap.add_argument("--jobs", type=int, default=int(os.environ.get("CMAKE_BUILD_PARALLEL_LEVEL") or 8))
    args = ap.parse_args()
    generated = args.build_dir.resolve() / "generated"
    LOCAL.append(generated)

    db = args.build_dir / "compile_commands.json"
    if not db.exists():
        print(f"run_clang_tidy: {db} missing; configure with "
              "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON", file=sys.stderr)
        return 2
    files = set()
    for e in json.loads(db.read_text()):
        p = (Path(e["directory"]) / e["file"]).resolve()
        if is_local(p) and p.suffix != ".S":  # clang-tidy reads no assembler
            files.add(str(p))
    files = sorted(files)
    if not files:
        print("run_clang_tidy: no local sources in compile database",
              file=sys.stderr)
        return 2

    def one(f: str):
        r = subprocess.run([args.clang_tidy, "-p", str(args.build_dir),
                            f"--exclude-header-filter={EXCLUDE_HEADERS}", "--quiet", f], capture_output=True, text=True)
        text = r.stdout + r.stderr
        diags = local_diagnostics(text)
        if r.returncode < 0:
            return f, 1, f"not analysed: clang-tidy was killed by {signal.Signals(-r.returncode).name}\n{text}"
        if diags:
            return f, 1, "".join(diags)
        # A diagnostic elsewhere (third-party code) explains a failure; nothing else does.
        if r.returncode != 0 and not DIAG_RE.search(text):
            return f, 1, f"not analysed: clang-tidy exited with {r.returncode}\n{text}"
        return f, 0, ""

    rc = 0
    for line in unlisted_headers(generated) + bare_nolints():
        rc = 1
        print(line)
    with ThreadPoolExecutor(args.jobs) as ex:
        for f, code, out in ex.map(one, files):
            if code != 0:
                rc = 1
                print(f"--- {f}\n{out}")
    print(f"run_clang_tidy: {len(files)} files, "
          f"{'FAILED' if rc else 'clean'}")
    return rc


if __name__ == "__main__":
    sys.exit(main())
