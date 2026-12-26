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


def test_tag():
    assert rel.tag_problems("v1.2.3", "1.2.3") == []
    for tag in ("1.2.3", "v1.2.4", "v1.2.3-rc1"):
        assert rel.tag_problems(tag, "1.2.3")


@pytest.mark.parametrize("tag", ["v1.2.3", "v1.2.3-dev"])
def test_a_development_version_is_no_release(tag):
    (problem,) = rel.tag_problems(tag, "1.2.3-dev")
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
