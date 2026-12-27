#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""tools/ci/check_release.py, and the switches that keep the workflows off.

  .venv/bin/python -B -m pytest tools/ci/test_check_release.py
"""

import re
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
import check_release as rel  # noqa: E402

WORKFLOWS = ROOT / ".github" / "workflows"
RELEASE = [
    "blasius-1.2.3.tar.gz",
    *(f"blasius-1.2.3-{py}-{plat}.whl" for py in ("cp312-abi3", "cp314-cp314t")
      for plat in ("manylinux_2_27_x86_64.manylinux_2_28_x86_64", "manylinux_2_28_aarch64", "macosx_15_0_arm64")),
]


def test_version():
    assert rel.version_problems("1.2.3", "1.2.3") == []
    for asked in ("", "v1.2.3", "1.2.4", "1.2.3-rc1", "1.2.3 ", "true"):
        assert rel.version_problems(asked, "1.2.3")


@pytest.mark.parametrize("asked", ["1.2.3", "1.2.3-dev"])
def test_a_development_version_is_no_release(asked):
    (problem,) = rel.version_problems(asked, "1.2.3-dev")
    assert "tools/set_version.py 1.2.3 " in problem


def test_a_trial_run_of_a_development_version():
    names = [n.replace("1.2.3", "1.2.3.dev0") for n in RELEASE]
    assert rel.file_problems(names, "1.2.3-dev") == []
    assert rel.file_problems(RELEASE, "1.2.3-dev")


def test_a_whole_release():
    assert rel.file_problems(RELEASE, "1.2.3") == []


@pytest.mark.parametrize("name", RELEASE)
def test_a_missing_file(name):
    assert len(rel.file_problems([n for n in RELEASE if n != name], "1.2.3")) == 1


def test_a_foreign_file():
    old = "blasius-1.2.2.tar.gz"
    assert rel.file_problems([*RELEASE, old], "1.2.3") == [f"unexpected file: {old}"]


CHANGELOG = """# Changelog

What changed.

## 1.2.3

### New features

- **A thing.** It does this,
  and that.

### Bug fixes

- Another.

## 1.2.2

- Old.
"""
SECTION = CHANGELOG.partition("## 1.2.3\n\n")[2].partition("\n\n## 1.2.2")[0]


@pytest.fixture
def tree(tmp_path, monkeypatch):
    """A tree of version 1.2.3, for a run of the script from its command line."""
    monkeypatch.setattr(rel, "ROOT", tmp_path)

    def write(changelog=CHANGELOG, mark=""):
        (tmp_path / "CMakeLists.txt").write_text(f'project("blasius"\n  VERSION 1.2.3)\nset(BLASIUS_VERSION_MARK "{mark}")\n')
        (tmp_path / "CHANGELOG.md").write_text(changelog)
    return write


@pytest.mark.parametrize("mark", ["", "-dev"])
def test_notes_print_the_section_of_this_version(tree, capsys, mark):
    tree(CHANGELOG.replace("## 1.2.3", f"## 1.2.3{mark}"), mark)
    assert rel.main(["notes"]) == 0
    assert capsys.readouterr() == (SECTION + "\n", "")


def test_the_last_section_ends_with_the_file():
    assert rel.section(CHANGELOG, "1.2.2") == "- Old."


NO_SECTION = CHANGELOG.replace("## 1.2.3", "## 1.2.30")
EMPTY = {
    "nothing": "",
    "only groups": "### New features\n\n### Bug fixes\n",
    "a comment": "### New features\n\n<!-- to do:\n- an entry -->\n",
}


@pytest.mark.parametrize("changelog", [NO_SECTION, CHANGELOG.replace("## 1.2.3", "## 1.2.3-dev"), ""])
@pytest.mark.parametrize("command", [["notes"], ["version", "1.2.3"]])
def test_a_release_without_a_section(tree, capsys, changelog, command):
    tree(changelog)
    assert rel.main(command) == 1
    out, err = capsys.readouterr()
    assert out == "" and "CHANGELOG.md has no section ## 1.2.3" in err


@pytest.mark.parametrize("text", EMPTY.values(), ids=EMPTY)
@pytest.mark.parametrize("command", [["notes"], ["version", "1.2.3"]])
def test_a_release_with_an_empty_section(tree, capsys, text, command):
    tree(f"# Changelog\n\n## 1.2.3\n\n{text}\n## 1.2.2\n\n- Old.\n")
    assert rel.main(command) == 1
    out, err = capsys.readouterr()
    assert out == "" and "the section ## 1.2.3 of CHANGELOG.md has no entries" in err


def test_a_release_with_its_section(tree):
    tree()
    assert rel.main(["version", "1.2.3"]) == 0


def test_the_groups_of_the_changelog():
    """docs/DEVELOPMENT.md, "Changelog": these groups, in this order, each with entries, and links that work on GitHub's release page."""
    order = ["New features", "Improvements", "Breaking changes", "Deprecations", "Bug fixes", "Documentation", "Internal"]
    text = (ROOT / "CHANGELOG.md").read_text()
    assert re.findall(r"\]\((?!https://)[^)]*\)", text) == []
    for version in re.split(r"^## ", text, flags=re.M)[1:]:
        parts = re.split(r"^### (.+)\n", version, flags=re.M)
        groups, bodies = parts[1::2], parts[2::2]
        assert groups == [g for g in order if g in groups], version.partition("\n")[0]
        assert all(re.search(r"^- ", body, re.M) for body in bodies), version.partition("\n")[0]


@pytest.mark.parametrize(("workflow", "job", "switch"), [("ci.yml", "tests", "BLASIUS_CI"), ("release.yml", "version", "BLASIUS_RELEASE")])
def test_the_first_job_waits_for_its_switch(workflow, job, switch):
    text = (WORKFLOWS / workflow).read_text()
    first = re.search(rf"^jobs:\n  {job}:\n((?:    .*\n|\n)+)", text, re.M)
    assert first, f"{job} is not the first job of {workflow}"
    condition = " ".join(re.search(r"    if: (.*(?:\n      .*)*)", first[1])[1].split())
    assert f"github.repository == 'mlxd/blasius' && vars.{switch} == 'on'" in condition


def test_every_release_job_follows_the_switch():
    """A job without `needs` would run with the switch off."""
    jobs = re.split(r"^  ([\w-]+):\n", (WORKFLOWS / "release.yml").read_text().partition("\njobs:\n")[2], flags=re.M)
    bodies = dict(zip(jobs[1::2], jobs[2::2]))
    assert set(bodies) >= {"version", "tests", "linux-wheels", "macos-wheels", "files", "pypi"}
    assert [name for name, body in bodies.items() if "\n    needs: " not in "\n" + body] == ["version"]


def test_only_the_upload_can_ask_for_a_token():
    texts = {p.name: p.read_text() for p in WORKFLOWS.glob("*.yml")}
    assert {n: t.count("id-token: write") for n, t in texts.items()} == {"ci.yml": 0, "tests.yml": 0, "release.yml": 1}


def test_actions_are_pinned_to_a_commit():
    for path in WORKFLOWS.glob("*.yml"):
        for used in re.findall(r"uses: (\S+)", path.read_text()):
            assert used.startswith("./") or re.fullmatch(r"[\w./-]+@[0-9a-f]{40}", used), f"{path.name}: {used}"
