# SPDX-License-Identifier: Apache-2.0
"""Options of toml_differential.py (src/config/CMakeLists.txt)."""

from pathlib import Path


def pytest_addoption(parser):
    group = parser.getgroup("blasius toml differential")
    group.addoption("--dump", required=True, help="the blasius_toml_dump executable")
    group.addoption("--corpus", type=Path, default=Path(__file__).resolve().parent / "corpus" / "toml",
                    help="the corpus directory (default: corpus/toml beside this file)")
    group.addoption("--mutants", type=int, default=3000, help="how many seeded mutants (default: 3000)")
    group.addoption("--work", type=Path, default=None, help="where the mutants are written (default: a tmp_path)")
