# SPDX-License-Identifier: Apache-2.0
"""Run every Python documentation example under doctest.

Run with pytest by wheel_check.py (test_doctest: the python.doctest CTest test,
labels docs and python) with the interpreter of the venv that holds the installed wheel, so
the examples call the real extension and the Shipped baseline it bundles. Two
kinds of example run:

  docstrings  every docstring of blasius, blasius._errors and the extension
              module blasius._blasius (doctest.testmod)
  Markdown    every ```pycon block of the site's Markdown pages: docs/**/*.md,
              README.md, GLOSSARY.md and examples/README.md. Not
              docs/research/ (frozen research notes, whose snippets need
              third-party packages). The blocks of one page run in
              order and share their names.

Each module and each page is one test, which runs its examples in a child
process of its own, as a fresh program would: configuration is process-wide,
and the first BLAS call resolves it.

Rules the check enforces, so no example is silently left out:

  - A Markdown Python example is a ```pycon block (with `>>>` prompts); a
    ```python or ```py block fails the check.
  - An example that can't run here is marked `# doctest: +SKIP`, and the
    example right before it is a comment giving the reason:
        >>> # skip: Accelerate exists only on macOS.
        >>> blasius.get_slot_info(blasius.dense_lp64).provider_name  # doctest: +SKIP

    python -B -m pytest doctest_check.py --src <repo>                # all of it
    python -B -m pytest doctest_check.py --src <repo> --markdown F   # only Markdown file F (the planted test)

Standard library and pytest.
"""

from __future__ import annotations

import doctest
import importlib
import os
import re
import subprocess
import sys
from pathlib import Path

MODULES = ("blasius", "blasius._errors", "blasius._blasius")
FENCE = re.compile(r"^(?P<fence>`{3,}|~{3,})\s*(?P<info>[^\s`]*)[^\n]*\n(?P<body>.*?)^(?P=fence)\s*$",
                   re.M | re.S)
FLAGS = doctest.ELLIPSIS | doctest.NORMALIZE_WHITESPACE
SKIP = doctest.OPTIONFLAGS_BY_NAME["SKIP"]
REASON = re.compile(r"^#\s*skip:\s*\S", re.I)


def markdown_pages(src: Path) -> list[Path]:
    pages = [p for p in sorted((src / "docs").rglob("*.md"))
             if p.relative_to(src / "docs").parts[0] != "research"]
    if sys.platform == "darwin":
        pages = [p for p in pages if p.name != "DROP_IN.md"]  # the drop-in libraries are for Linux
    return pages + [src / "README.md", src / "GLOSSARY.md", src / "examples" / "README.md"]


def check_skips(test: doctest.DocTest) -> list[str]:
    """Each +SKIP example comes right after a `>>> # skip: <reason>` line.

    doctest drops comment-only lines, so the reason is read from the text."""
    problems = []
    lines = (test.docstring or "").splitlines()
    for ex in test.examples:
        if ex.options.get(SKIP):
            before = lines[ex.lineno - 1].strip() if ex.lineno > 0 else ""
            if not REASON.match(before.removeprefix(">>>").strip()):
                line = (test.lineno or 0) + ex.lineno + 1
                problems.append(f"{test.filename}:{line}: a +SKIP example needs a `>>> # skip: <reason>` "
                                f"line right before it")
    return problems


def run_tests(tests: list[doctest.DocTest]) -> tuple[int, int, int]:
    """Run tests; returns (failed, attempted, skipped)."""
    problems = [p for t in tests for p in check_skips(t)]
    for p in problems:
        print(f"FAIL: {p}")
    runner = doctest.DocTestRunner(optionflags=FLAGS)
    skipped = 0
    for t in tests:
        skipped += sum(1 for ex in t.examples if ex.options.get(SKIP))
        runner.run(t, clear_globs=False)  # the blocks of a page share their names
    r = runner.summarize(verbose=False)
    return r.failed + len(problems), r.attempted, skipped


def one_module(name: str) -> int:
    module = importlib.import_module(name)
    tests = [t for t in doctest.DocTestFinder().find(module) if t.examples]
    failed, attempted, skipped = run_tests(tests)
    print(f"{name}: {attempted} examples in {len(tests)} docstrings, {skipped} skipped, {failed} failed")
    return 1 if failed else 0


def one_page(path: Path) -> int:
    text = path.read_text()
    parser = doctest.DocTestParser()
    tests, bad = [], []
    for m in FENCE.finditer(text):
        info, line = m.group("info").lower(), text.count("\n", 0, m.start())
        if info in ("python", "py", "python3"):
            bad.append(f"{path}:{line + 1}: a ```{info} block: write Python examples as ```pycon "
                       f"with >>> prompts, so they run")
        elif info == "pycon":
            tests.append(parser.get_doctest(m.group("body"), {}, f"{path.name}:{line + 1}", str(path), line + 1))
    # One page is one program: its blocks share their names, in order.
    globs: dict = {"__name__": "__main__"}
    for t in tests:
        t.globs = globs
    for b in bad:
        print(f"FAIL: {b}")
    if not tests:
        return 1 if bad else 0
    failed, attempted, skipped = run_tests(tests)
    print(f"{path}: {attempted} examples in {len(tests)} blocks, {skipped} skipped, {failed + len(bad)} failed")
    return 1 if failed or bad else 0


def run_child(kind: str, what: str) -> int:
    """The child process: one module or one page."""
    os.environ.setdefault("BLASIUS_CONFIG", "")
    return one_module(what) if kind == "module" else one_page(Path(what))


CHILD = "import sys; sys.path.insert(0, sys.argv[1]); import doctest_check; sys.exit(doctest_check.run_child(*sys.argv[2:]))"


def jobs(config) -> list[tuple[str, str]]:
    """(kind, module or page) for every module and page, or for the --markdown files only."""
    src = Path(config.getoption("--src")).resolve()
    markdown = config.getoption("--markdown")
    if markdown:
        return [("page", str(Path(m).resolve())) for m in markdown]
    return [("module", m) for m in MODULES] + [("page", str(p)) for p in markdown_pages(src)]


def pytest_generate_tests(metafunc):
    if "job" in metafunc.fixturenames:
        js = jobs(metafunc.config)
        src = Path(metafunc.config.getoption("--src")).resolve()
        ids = [w if k == "module" else str(Path(w).relative_to(src)) if Path(w).is_relative_to(src) else Path(w).name
               for k, w in js]
        metafunc.parametrize("job", js, ids=ids)


def test_examples_run(job):
    kind, what = job
    p = subprocess.run([sys.executable, "-B", "-c", CHILD, str(Path(__file__).resolve().parent), kind, what],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(p.stdout, end="")
    assert p.returncode == 0, p.stdout
