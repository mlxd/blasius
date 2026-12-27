#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""No assembler source and no inline instruction in the tree (ADR 0020): BLASius compiles on any
processor its compiler knows.

clang-tidy's portability-no-assembler finds inline instructions in what the lint build compiles.
This covers the rest: assembler files, a build that turns the language on, and code that is
generated or compiled elsewhere. A label, `int f(void) __asm__("name");`, holds no instruction and
only names a symbol, so it is no match.

  .venv/bin/python -B -m pytest tools/ci/test_no_assembly.py
"""

import re
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]

# The one statement: a symbol version, for which Clang has nothing else (the file says so).
ALLOWED = {"src/isolation/tests/fixtures/fake_versioned.c": '__asm__(".symver'}

# A label follows a declarator, so there is a `)` or, in a macro, a parameter's name before it. A
# statement starts a line or follows one of `{};`, a quote (a generator's text) or a macro's head.
STATEMENT = re.compile(r"""(?:^|[{};'"]|\#define\s+\w+(?:\([^)]*\))?)\s*(?:__asm__|__asm|asm)\s*(?:volatile|__volatile__|goto)?\s*[({]
                           |\b(?:__asm__|__asm|asm)\s+(?:volatile|__volatile__|goto)\b""", re.VERBOSE)
LANGUAGE = re.compile(r"\benable_language\s*\([^)]*\bASM|\bLANGUAGES\b[^)]*\bASM\b", re.IGNORECASE)


def statements(text: str) -> list[str]:
    return [line.strip() for line in text.splitlines() if STATEMENT.search(line)]


def tracked() -> list[str]:
    files = subprocess.run(["git", "ls-files", "-z"], cwd=ROOT, capture_output=True, check=True).stdout.decode().split("\0")
    return [f for f in files if f and (ROOT / f).is_file() and not f.startswith("docs/") and f != "tools/ci/test_no_assembly.py"]


@pytest.fixture(scope="module")
def files() -> list[str]:
    found = tracked()
    assert "src/mgr/fortran_stubs.cpp" in found
    return found


def test_no_assembler_file(files):
    assert [f for f in files if Path(f).suffix in (".S", ".s", ".asm", ".sx")] == []


def test_no_build_turns_the_assembler_on(files):
    cmake = [f for f in files if f.endswith((".cmake", "CMakeLists.txt", ".cmake.in"))]
    assert [f for f in cmake if LANGUAGE.search((ROOT / f).read_text())] == []


def test_no_inline_instruction(files):
    code = [f for f in files if Path(f).suffix in (".c", ".h", ".cpp", ".hpp", ".inc", ".in", ".py", ".cmake", ".txt")]
    found = {f: s for f in code if (s := statements((ROOT / f).read_text(errors="replace")))}
    assert found.keys() == ALLOWED.keys(), found
    for f, (statement,) in found.items():
        assert statement.startswith(ALLOWED[f])


@pytest.mark.parametrize(("line", "expected"), [
    ('__asm__("jmp *%rax");', True),
    ('    asm volatile("" ::: "memory");', True),
    ('#define KEEP(p) __asm__ volatile("" : "+r"(p))', True),
    ("#define NOP __asm__(\"nop\")", True),
    ("""    source += f'__asm__(".globl {name}");'""", True),
    ('int f(void) { asm("nop"); }', True),
    ('void* realDlopen(const char* path, int flags) __asm__("__real_dlopen");', False),
    ("#define BL_FN(ret, name, params, args) ret name params __asm__(LABEL(name));", False),
    ("#define NAMED(x)  __asm__(TEXT(x))", True),
    (" * through an asm label (GCC, Clang)", False),
])
def test_the_matcher(line, expected):
    assert bool(statements(line)) == expected
