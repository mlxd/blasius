#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Every registered CTest test carries the properties its registration wrote.

A list-valued test property (LABELS, ENVIRONMENT) can lose elements on the way
to CTest without any error:

  - `catch_discover_tests(... PROPERTIES LABELS "config;swap")` flattens the
    PROPERTIES list, so CTest sees `LABELS config` and a property named `swap`
    (and `ENVIRONMENT "A=1;B=2"` gives `ENVIRONMENT A=1` and a property `B=2`).
  - `cmake_parse_arguments(PARSE_ARGV ...)` keeps a quoted `"presets;cells"` as
    one escaped element, so a helper that forwards it gives one label spelled
    `presets;cells`.

Either way the test silently drops out of a `ctest -L` set or runs without an
environment variable it was meant to have. This check reads CTest's own view
(`ctest --show-only=json-v1`) of a build tree and fails when any test has

  - a property name CMake does not know (a list element turned into a name),
  - a label holding `;` (two labels glued into one), or
  - an ENVIRONMENT entry with no `=`.

    python -I -B -m pytest check_ctest_properties.py --ctest <ctest> --cmake <cmake> --build-dir <dir>

Run it after the build: Catch2 discovers its tests when each test program links.
"""

import json
import subprocess

import pytest


def known_property_names(cmake):
    """Every property name CMake documents, of any scope."""
    out = subprocess.run([cmake, "--help-property-list"], check=True,
                         capture_output=True, text=True).stdout
    return {line.strip() for line in out.splitlines() if line.strip()}


def problems_of(test, known):
    """The mangled properties of one test, as human-readable strings."""
    found = []
    for prop in test.get("properties", []):
        name, value = prop["name"], prop["value"]
        if name not in known:
            found.append(f"unknown property {name!r} = {value!r} (a flattened list element?)")
        elif name == "LABELS":
            found.extend(f"label {label!r} holds ';'" for label in value if ";" in label)
        elif name == "ENVIRONMENT":
            found.extend(f"ENVIRONMENT entry {entry!r} has no '='" for entry in value if "=" not in entry)
    return found


@pytest.fixture(scope="module")
def listing(request):
    """CTest's own view of the build tree's tests."""
    out = subprocess.run([request.config.getoption("--ctest"), "--test-dir", request.config.getoption("--build-dir"),
                          "--show-only=json-v1"], check=True, capture_output=True, text=True).stdout
    return json.loads(out)["tests"]


def test_properties_not_mangled(request, listing):
    known = known_property_names(request.config.getoption("--cmake"))
    problems = [f"{test['name']}: {problem}" for test in listing for problem in problems_of(test, known)]
    assert listing, "ctest lists no tests"
    assert not problems, f"{len(problems)} mangled properties in {len(listing)} tests:\n" + "\n".join(problems)
