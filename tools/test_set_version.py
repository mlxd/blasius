#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""tools/set_version.py, and that this tree states one version.

  .venv/bin/python -B -m pytest tools/test_set_version.py
"""

import subprocess
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import set_version as sv  # noqa: E402

CMAKE = 'project("blasius"\n        VERSION 0.1.0\n        LANGUAGES C)\n\nset(BLASIUS_VERSION_MARK "")\n'
CHANGELOG = "# Changelog\n\n## 0.1.0\n\nPin `blasius>=0.1.0,<0.2`.\n"
V = sv.Version.parse("0.2.0-dev")


@pytest.fixture
def tree(tmp_path):
    (tmp_path / "CMakeLists.txt").write_text(CMAKE)
    (tmp_path / "page.md").write_text("find_package(BLASius 0.1 REQUIRED)\nTested with 0.1.0.\n")
    (tmp_path / "CHANGELOG.md").write_text(CHANGELOG)
    subprocess.run(["git", "init", "-q", str(tmp_path)], check=True)
    subprocess.run(["git", "-C", str(tmp_path), "add", "."], check=True)
    return tmp_path


def test_this_tree_states_one_version():
    if not (sv.ROOT / ".git").exists():
        print("BLASIUS_SKIP: not a git checkout")
        pytest.skip("not a git checkout")
    assert sv.main(["--check"]) == 0


def test_set_then_check(tree):
    assert sv.main(["0.2.0-dev"], tree) == 0
    assert str(sv.stated((tree / "CMakeLists.txt").read_text())) == "0.2.0-dev"
    # What a past release did stays.
    assert (tree / "page.md").read_text() == "find_package(BLASius 0.2 REQUIRED)\nTested with 0.1.0.\n"
    assert sv.main(["--check"], tree) == 0


def test_a_release_removes_the_mark(tree):
    sv.main(["0.2.0-dev"], tree)
    sv.main(["0.2.0"], tree)
    assert 'set(BLASIUS_VERSION_MARK "")' in (tree / "CMakeLists.txt").read_text()
    assert str(sv.stated((tree / "CMakeLists.txt").read_text())) == "0.2.0"


def test_check_names_the_line(tree, capsys):
    (tree / "CMakeLists.txt").write_text(CMAKE.replace("0.1.0", "0.2.0"))
    assert sv.main(["--check"], tree) == 1
    assert "page.md:1: find_package(BLASius 0.1 REQUIRED)" in capsys.readouterr().err


def test_the_changelog_follows_the_version(tree):
    path = tree / "CHANGELOG.md"
    past = CHANGELOG.partition("## 0.1.0")[2]
    sv.main(["0.2.0-dev"], tree)
    assert path.read_text() == f"# Changelog\n\n## 0.2.0-dev\n\n## 0.1.0{past}"
    sv.main(["0.2.0"], tree)
    assert path.read_text() == f"# Changelog\n\n## 0.2.0\n\n## 0.1.0{past}"
    sv.main(["0.2.0"], tree)
    sv.main(["0.3.0-dev"], tree)
    assert path.read_text() == f"# Changelog\n\n## 0.3.0-dev\n\n## 0.2.0\n\n## 0.1.0{past}"


@pytest.mark.parametrize("version", ["0.2.0-dev", "0.2.0"])
@pytest.mark.parametrize("top", ["## 0.1.0", "## 0.3.0-dev", "## Unreleased", ""])
def test_check_refuses_another_top_section(tree, capsys, version, top):
    sv.main([version], tree)
    assert sv.main(["--check"], tree) == 0
    (tree / "CHANGELOG.md").write_text(f"# Changelog\n\n{top}\n\n- An entry.\n")
    capsys.readouterr()
    assert sv.main(["--check"], tree) == 1
    assert f"CHANGELOG.md: the top section is {top or 'missing'}, expected ## {version}" in capsys.readouterr().err


@pytest.mark.parametrize(("old", "new"), [
    ("FIND_PACKAGE_ARGS NAMES BLASius 0.1)", "FIND_PACKAGE_ARGS NAMES BLASius 0.2)"),
    ('"blasius>=0.1.0,<0.2"', '"blasius>=0.2.0.dev0,<0.3"'),
    ('"blasius-jax>=0.1.0,<0.2"', '"blasius-jax>=0.2.0.dev0,<0.3"'),
    ("dependency('blasius', version: ['>=0.1', '<0.2'])", "dependency('blasius', version: ['>=0.2', '<0.3'])"),
    ("dependency('blasius', method: 'pkg-config', version: ['>=0.1.0', '<0.2'])",
     "dependency('blasius', method: 'pkg-config', version: ['>=0.2.0', '<0.3'])"),
    ("dependency('blasius-compat', version: '>=0.1')", "dependency('blasius-compat', version: '>=0.2')"),
    ("[blasius >= 0.1 blasius < 0.2]", "[blasius >= 0.2 blasius < 0.3]"),
    ("auditwheel repair --exclude libblasius.so.0.1 -w", "auditwheel repair --exclude libblasius.so.0.2 -w"),
    ("pip wheel blasius-0.1.0.tar.gz", "pip wheel blasius-0.2.0.tar.gz"),
    ("revision = v0.1.0", "revision = v0.2.0"),
    ("numpy>=0.1.0,<0.2", "numpy>=0.1.0,<0.2"),
])
def test_what_is_a_version_of_blasius(old, new):
    assert sv.updated(old, V) == new
    assert sv.updated(new, V) == new


@pytest.mark.parametrize("text", ["0.2", "v0.2.0", "0.2.0.dev0", "0.2.0-rc1", ""])
def test_other_spellings_are_refused(text):
    with pytest.raises(ValueError):
        sv.Version.parse(text)


def test_pip_spelling():
    assert (V.pip, sv.Version.parse("0.2.0").pip) == ("0.2.0.dev0", "0.2.0")
