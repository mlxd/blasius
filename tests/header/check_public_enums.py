#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Every public C enum is `int` under C++ and in C, and both enum checks list it.

Each C enum in a header under include/blasius/ is
generated from an `enum class … : int` in include/blasius/abi/ (an anonymous C
enum, such as BLASIUS_LAPACK_INFO_BASE, from a `constexpr int`). Two compiled
checks hold one line per enum:

  enum_int_base.cpp  static_assert(int_based<E>), C++20: the underlying type is int
                     (int_constant<decltype(FIRST)> for an anonymous enum: an int)
  enum_size_c.c      _Static_assert(sizeof(E) == sizeof(int), ...), C11: still int-sized

These tests keep them complete. They read every header under include/blasius/
(comments stripped) and fail when an enum in the abi C++ declarations is not
`enum class … : int`, or when a C enum is missing from either list, or a list
names an enum that no header declares. A C enum is named by its typedef name,
else its tag, else its first enumerator.

  python -I -B -m pytest check_public_enums.py --src <repo>
"""

import re
from pathlib import Path

import pytest

ENUM = re.compile(r"\benum\s+(?P<tag>[A-Za-z_]\w*\s+)?\{(?P<body>[^}]*)\}\s*(?P<name>[A-Za-z_]\w*)?\s*;")
CXX_ENUM = re.compile(r"\benum\s+(?:class\s+)?(?P<name>\w+)\s*(?P<base>:\s*\w+)?\s*\{")
CXX_ENTRY = re.compile(r"^static_assert\((?:int_based<(?P<name>\w+)>|int_constant<decltype\((?P<first>\w+)\)>)\);", re.M)
C_ENTRY = re.compile(r"^_Static_assert\(sizeof\((?P<name>\w+)\) == sizeof\(int\)", re.M)


def strip_comments(text):
    """The text without C comments, so `enum` in prose and doc examples is not read."""
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def declared_enums(include_dir):
    """{name: header} for every C enum in the public headers; and the abi C++ enums that are not `enum class … : int`."""
    enums, missing_base = {}, []
    for header in sorted(include_dir.glob("*.h")):
        for m in ENUM.finditer(strip_comments(header.read_text())):
            first = m["body"].split("=")[0].split(",")[0].strip()
            name = m["name"] or (m["tag"] or "").strip() or first
            enums[name] = header.name
    for header in sorted((include_dir / "abi").glob("*.hpp")):
        for m in CXX_ENUM.finditer(strip_comments(header.read_text())):
            if "enum class" not in m[0] or (m["base"] or "").replace(" ", "") != ":int":
                missing_base.append(f"abi/{header.name}: enum {m['name']}")
    return enums, missing_base


HERE = Path(__file__).resolve().parent
CXX_LIST = {m["first"] or m["name"] for m in CXX_ENTRY.finditer((HERE / "enum_int_base.cpp").read_text())}
C_LIST = {m["name"] for m in C_ENTRY.finditer((HERE / "enum_size_c.c").read_text())}


@pytest.fixture(scope="module")
def declared(src):
    return declared_enums(src / "include" / "blasius")


def test_enums_found(declared):
    enums, _ = declared
    assert enums, "no enum found under include/blasius/: the pattern no longer matches"


def test_abi_enums_are_int_based(declared):
    _, missing_base = declared
    assert not missing_base, f"not `enum class … : int`: {missing_base}"


@pytest.mark.parametrize("label, listed", [("enum_int_base.cpp", CXX_LIST), ("enum_size_c.c", C_LIST)],
                         ids=["enum_int_base.cpp", "enum_size_c.c"])
def test_list_complete(declared, label, listed):
    enums, _ = declared
    unlisted = [f"{n} ({enums[n]})" for n in sorted(enums.keys() - listed)]
    assert not unlisted, f"{label} does not list {unlisted}"
    stale = sorted(listed - enums.keys())
    assert not stale, f"{label} lists {stale}, which no public header declares"
