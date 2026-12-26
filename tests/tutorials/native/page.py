# SPDX-License-Identifier: Apache-2.0
"""Go through a page of docs/tutorials as its reader does: save every program it shows, run every
command in one shell, in order, and compare the output blocks with what the commands printed.

BLASius and the compiler are this test's. So the lines that make a Python environment and install
packages are left out, and `python`, `cc`, `c++` and `flang` are the commands that the test hands in.
"""

import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

from programs import ROOT, table

FENCE = re.compile(r"^```(\S+)(?: (\S+))?\n(.*?)^```$", re.M | re.S)
FOR_MACS = "accelerate"
SETUP = ("python3 -m venv ", ". tutorial/bin/activate", "pip install ")


def commands(folder: Path, programs: dict[str, list]) -> Path:
    """A folder with a command for each of `programs`, to put first on PATH."""
    folder.mkdir()
    for name, words in programs.items():
        words = [shutil.which(words[0]) or words[0], *words[1:]]  # a full path, so it never finds itself
        path = folder / name
        path.write_text(f'#!/bin/sh\nexec {shlex.join(map(str, words))} "$@"\n')
        path.chmod(0o755)
    return folder


def steps(page: str) -> list[tuple[list[str], str]]:
    """The page as shell steps: the lines of each, and the output that the page shows after it."""
    out: list[tuple[list[str], str]] = []
    files: list[str] = []
    seen: set[str] = set()
    for language, argument, body in FENCE.findall((ROOT / "docs" / "tutorials" / f"{page}.md").read_text()):
        if language == "{literalinclude}":
            source = (ROOT / "docs" / "tutorials" / argument).resolve()
            if argument not in seen:  # later ones show a part of it again
                folder, *inside = source.relative_to(ROOT / "examples").parts  # tutorials/<language>/, or demos/
                target = "/".join(inside[1:] if folder == "tutorials" else inside)
                files.append(f"cp {shlex.quote(str(source))} {shlex.quote(target)}")
            seen.add(argument)
        elif language == "sh":
            lines = [line for line in body.splitlines() if not line.startswith(SETUP)]
            assert not any("venv" in line or "pip " in line for line in lines), lines
            out.append((files + lines, ""))
            files = []
        elif language == "text":
            assert out and not out[-1][1], f"an output with no command:\n{body}"
            out[-1] = (out[-1][0], body)
    assert not files, f"shown after the last command: {files}"
    return out


def check_page(page: str, cwd: Path, env: dict[str, str], bin_dir: Path, times: bool = False) -> str:
    """Run the page in `cwd`. Returns everything that it printed. With `times`, the page shows times, which differ from
    run to run, and only the first word of each line has to be there."""
    mac = sys.platform == "darwin"
    todo = [step for step in steps(page) if mac or not any(FOR_MACS in line for line in step[0])]
    assert any(shown for _, shown in todo)
    mark = "@@ next step @@"
    script = "\n".join("\n".join([*lines, f"echo '{mark}'"]) for lines, _ in todo)
    p = subprocess.run(["sh", "-ec", script], cwd=cwd, env=env | {"PATH": f"{bin_dir}:{env['PATH']}"},
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(p.stdout)
    assert p.returncode == 0, f"exit status {p.returncode}"
    printed = p.stdout.split(mark + "\n")
    assert len(printed) == len(todo) + 1
    for (lines, shown), output in zip(todo, printed):
        if times:
            rows = [[line.split()[0] for line in text.splitlines() if re.match("[a-z]", line)] for text in (shown, output)]
            assert set(rows[0]) <= set(rows[1]), f"{lines}\nprinted\n{output}\nand the page shows\n{shown}"
            continue
        if mac:
            shown = shown.replace(".so\n", ".dylib\n")
        assert output.endswith(shown), f"{lines}\nprinted\n{output}\nand the page shows\n{shown}"
        if any(FOR_MACS in line for line in lines):
            assert output.endswith(table() + "BLASius used Accelerate\n"), output
    return p.stdout


def python_for_installed(folder: Path, prefix: Path) -> list:
    """A `python` whose `import blasius` tells where the BLASius installed in `prefix` is, as the wheel's does."""
    folder.mkdir()
    (folder / "blasius.py").write_text(f"""\
def get_lib_dir(): return {str(prefix / "lib")!r}
def get_include_dir(): return {str(prefix / "include")!r}
def get_cmake_dir(): return {str(prefix / "lib" / "cmake" / "BLASius")!r}
""")
    return ["env", f"PYTHONPATH={folder}", sys.executable]
