#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Every coding agent gets the same rules: AGENTS.md, and the blocked commands of agents/safety.md.

  .venv/bin/python -m pytest tools/ci/test_agent_files.py
"""

import itertools
import json
import re
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]


def listed() -> tuple[set, set]:
    """The two columns of the table in agents/safety.md: never, and ask first."""
    section = (ROOT / "agents" / "safety.md").read_text().split("## Blocked commands")[1].split("\n## ")[0]
    rows = [[re.findall(r"`([^`]+)`", cell) for cell in line.split("|")[1:3]] for line in section.splitlines() if line.startswith("|")]
    never, ask = ({c for row in rows for c in row[i]} for i in (0, 1))
    assert never and ask
    return never, ask


def claude() -> tuple[set, set]:
    permissions = json.loads((ROOT / ".claude" / "settings.json").read_text())["permissions"]
    return tuple({m[1] for rule in permissions[key] if (m := re.fullmatch(r"Bash\((.*):\*\)", rule))} for key in ("deny", "ask"))


def codex() -> tuple[set, set]:
    """The rules are Starlark; a file of plain calls is Python too."""
    out = {"forbidden": set(), "prompt": set()}

    def prefix_rule(pattern, decision, justification):
        assert justification
        words = [w if isinstance(w, list) else [w] for w in pattern]
        out[decision].update(" ".join(c) for c in itertools.product(*words))

    exec((ROOT / ".codex" / "rules" / "safety.rules").read_text(), {"prefix_rule": prefix_rule})
    return out["forbidden"], out["prompt"]


@pytest.mark.parametrize("agent", [claude, codex])
def test_blocks_the_listed_commands(agent):
    assert agent() == listed()


@pytest.mark.parametrize("name", ["CLAUDE.md", "GEMINI.md"])
def test_only_points_to_the_rules(name):
    assert (ROOT / name).read_text().strip() == "@AGENTS.md"


def test_the_rules_name_no_agent():
    for page in [ROOT / "AGENTS.md", *(ROOT / "agents").glob("*.md")]:
        assert not re.search(r"claude|codex|gemini|copilot|cursor", page.read_text(), re.I), page.name
