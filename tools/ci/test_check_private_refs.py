#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Unit tests for check_private_refs.py, one or more per match and allow rule.

Each rule gets a case that must be reported and a case that must not. The scope
tests build a throwaway git repository, since the script finds its files with
`git ls-files`. Lines that spell a match carry the script's per-line marker, so
this file passes the check it tests. Run with the repo tooling venv:

  .venv/bin/python -m pytest tools/ci/test_check_private_refs.py
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import check_private_refs as cpr  # noqa: E402


# A word list like the one WORDS_FILE holds, with a pattern of each kind.
WORDS_TEXT = "# a comment\n\ntracker_repo\n(?i)\\bplanword\n\\bProjectName\\b\n"
WORDS = [re.compile(p) for p in ("tracker_repo", r"(?i)\bplanword", r"\bProjectName\b")]


def matches(line: str, path: str = "notes.md") -> list[str]:
    return [m for _, m in cpr.scan_line(line, path, WORDS)]


# ---------------------------------------------------------------------------
# Match rules: each line must report exactly these matches.

@pytest.mark.parametrize(("line", "expected"), [
    # A listed word, anywhere.
    ("see tracker_repo#12", ["tracker_repo"]),
    ("example.org/me/tracker_repo/issues/7", ["tracker_repo"]),
    # Bare issue numbers.
    ("fixed in #12.", ["#12"]),  # private-refs: allow
    ("#7 at the start", ["#7"]),  # private-refs: allow
    ("(#316, #1234)", ["#316", "#1234"]),  # private-refs: allow
    # A number after a word, '/' or '&' is not bare.
    ("upstream openblas-libs#281", []),
    ("OpenBLAS#4532 and numpy#99", []),
    ("a URL path /#12 fragment", []),
    ("an entity &#38; in HTML", []),
    # A number glued to a word is not bare.
    ("anchor (#3-usage) and #12ab", []),
    # A listed pattern keeps its own flags and word boundaries.
    ("planword, PlanWords", ["planword", "PlanWord"]),
    ("on ProjectName.", ["ProjectName"]),
    ("projectname, ProjectNames", []),
])
def test_match_rules(line, expected):
    assert matches(line) == expected


def test_columns_are_one_based_and_sorted():
    line = "planword #4 tracker_repo"  # private-refs: allow
    assert cpr.scan_line(line, "a.md", WORDS) == [
        (1, "planword"), (10, "#4"), (13, "tracker_repo")]  # private-refs: allow


def test_without_a_word_list_only_numbers_are_reported():
    assert cpr.scan_line("planword #4", "a.md") == [(10, "#4")]  # private-refs: allow


# ---------------------------------------------------------------------------
# Allow rules.

@pytest.mark.parametrize(("line", "expected"), [
    # CTest test numbers.
    ("Test #12: blas.dgemm", []),
    ("see test #12", ["#12"]),  # private-refs: allow
    # Runtime error numbers.
    ("OMP: Error #15: Initializing libiomp5.so", []),
    # Upstream project numbers.
    ("tracked upstream as openblas-libs#281", []),
])
def test_allow_rules(line, expected):
    assert matches(line) == expected


def test_marker_allows_the_whole_line():
    line = "#5 tracker_repo ProjectName  # private-refs: allow"
    assert matches(line) == []
    assert matches(line.replace("allow", "")) == ["#5", "tracker_repo", "ProjectName"]  # private-refs: allow


@pytest.mark.parametrize("path", ["style.css", "logo.svg"])
@pytest.mark.parametrize("colour", ["#333", "#3333", "#333333", "#33333333"])  # private-refs: allow
def test_hex_colours_in_css_and_svg(path, colour):
    assert matches(f"fill: {colour};", path) == []


def test_non_colour_lengths_in_css_are_still_numbers():
    assert matches("fill: #33;", "style.css") == ["#33"]  # private-refs: allow


def test_hex_colour_lengths_elsewhere_are_still_numbers():
    assert matches("fill: #333;", "notes.md") == ["#333"]  # private-refs: allow


# ---------------------------------------------------------------------------
# Scope: tracked_files, scan_file and main against a throwaway repository.

FILES = {
    "README.md": "see #7\n",  # private-refs: allow
    "src/a.cpp": "// fine\n// ProjectName here\n",
    "docs/findings/f.md": "#3\n",  # private-refs: allow
    "docs/research.md": "#1\n",  # private-refs: allow
    "docs/research/r.md": "#1\n",  # private-refs: allow
    "agents/a.md": "#1\n",  # private-refs: allow
    cpr.WORDS_FILE: WORDS_TEXT,
    "AGENTS.md": "#1\n",  # private-refs: allow
    "docs/AGENTS.md": "#2\n",  # private-refs: allow
}


@pytest.fixture
def repo(tmp_path: Path) -> Path:
    """A git repository holding FILES, a binary file and one untracked file."""
    root = tmp_path.resolve()
    for rel, text in FILES.items():
        (root / rel).parent.mkdir(parents=True, exist_ok=True)
        (root / rel).write_text(text)
    (root / "logo.png").write_bytes(b"\x89PNG\r\n\x1a\n\xff\xfe #9")  # private-refs: allow
    subprocess.run(["git", "init", "-q"], cwd=root, check=True)
    subprocess.run(["git", "add", "."], cwd=root, check=True)
    (root / "untracked.md").write_text("#8\n")  # private-refs: allow
    return root


@pytest.fixture
def run_main(repo: Path, monkeypatch, capsys):
    """Run cpr.main with ROOT pointed at the throwaway repository."""
    monkeypatch.setattr(cpr, "ROOT", repo)

    def run(argv: list[str]) -> tuple[int, str, str]:
        rc = cpr.main(argv)
        captured = capsys.readouterr()
        return rc, captured.out, captured.err

    return run


def test_whole_tree_skips_exclusions_and_untracked_files(repo):
    assert cpr.tracked_files(repo, []) == [
        "README.md", "docs/AGENTS.md", "docs/findings/f.md", "logo.png", "src/a.cpp"]


@pytest.mark.parametrize("entry", cpr.EXCLUDED)
def test_every_exclusion_is_skipped(entry):
    assert cpr.excluded(entry + "x" if entry.endswith("/") else entry)


@pytest.mark.parametrize("rel", ["docs/findings/f.md", "docs/AGENTS.md", "agentsx/a.md", "docs/research.mdx"])
def test_near_misses_are_not_excluded(rel):
    assert not cpr.excluded(rel)


def test_directory_and_file_arguments(repo):
    assert cpr.tracked_files(repo, [str(repo / "docs")]) == ["docs/AGENTS.md", "docs/findings/f.md"]
    assert cpr.tracked_files(repo, [str(repo / "src/a.cpp")]) == ["src/a.cpp"]


def test_excluded_paths_stay_excluded_when_named(repo):
    assert cpr.tracked_files(repo, [str(repo / "docs/research")]) == []


@pytest.mark.parametrize("missing", ["untracked.md", "no/such/path"])
def test_argument_matching_no_tracked_file_is_an_error(repo, missing):
    with pytest.raises(ValueError):
        cpr.tracked_files(repo, [str(repo / missing)])


def test_scan_file_reports_line_numbers_and_skips_binaries(repo):
    assert cpr.scan_file(repo, "src/a.cpp", WORDS) == [("src/a.cpp", 2, 4, "ProjectName")]
    assert cpr.scan_file(repo, "logo.png") == []


def test_main_prints_sorted_reports_and_exits_1(run_main):
    rc, out, _ = run_main([])
    assert rc == 1
    assert out.splitlines() == [
        "README.md:1:5: #7",  # private-refs: allow
        "docs/AGENTS.md:1:1: #2",  # private-refs: allow
        "docs/findings/f.md:1:1: #3",  # private-refs: allow
        "src/a.cpp:2:4: ProjectName",
    ]


def test_main_exits_0_when_clean_and_2_on_a_bad_path(repo, run_main):
    (repo / "src/a.cpp").write_text("// fine\n")
    assert run_main([str(repo / "src")]) == (0, "", "")
    rc, _, err = run_main([str(repo / "no/such/path")])
    assert rc == 2
    assert "no tracked file matches" in err


def test_word_list_is_read_without_comments_and_blank_lines(repo):
    assert cpr.load_words(repo) == WORDS


def test_a_missing_word_list_is_an_error_only_beside_agents_md(repo, run_main):
    (repo / cpr.WORDS_FILE).unlink()
    rc, _, err = run_main([])
    assert rc == 2
    assert f"{cpr.WORDS_FILE} is missing" in err
    (repo / "AGENTS.md").unlink()
    rc, out, _ = run_main([])
    assert rc == 1
    assert "ProjectName" not in out and "README.md:1:5: #7" in out  # private-refs: allow
