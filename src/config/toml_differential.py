#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Differential test of the blasius.toml reader against Python's tomllib.

  python -I -B -m pytest toml_differential.py --dump <toml_dump executable>
      [--corpus <dir>] [--mutants N] [--work <dir>]

Corpus file names carry the expected status: ok_*, unsupported_*,
syntax_error_*, duplicate_key_*. On top of that exact check, every file and
every random mutation of one must satisfy, against tomllib (Python >= 3.11):

  * reader accepts      -> tomllib accepts and the values are identical
  * tomllib accepts     -> reader accepts, or says "unsupported"
  * tomllib rejects     -> reader rejects (any status)

so the subset never misparses; it only declines. Each corpus file is one
test; the seeded mutants are one more.
"""
import json
import random
import subprocess
import tomllib
from pathlib import Path

import pytest


def run_dump(exe, files):
    out = []
    # Batches keep the command line short.
    for i in range(0, len(files), 200):
        batch = files[i : i + 200]
        res = subprocess.run([exe, *map(str, batch)], capture_output=True, check=True)
        out += [json.loads(line) for line in res.stdout.decode("utf-8").splitlines()]
    assert len(out) == len(files), "dump printed the wrong number of records"
    return out


def flatten(d, prefix=""):
    flat = {}
    for k, v in d.items():
        key = prefix + k
        if isinstance(v, dict):
            flat.update(flatten(v, key + "."))
        else:
            flat[key] = v
    return flat


def toml_view(data):
    """tomllib's flat view of `data`, or None if tomllib rejects it."""
    try:
        return flatten(tomllib.loads(data.decode("utf-8")))
    except (tomllib.TOMLDecodeError, UnicodeDecodeError, RecursionError):
        return None


def same_value(a, b):
    if isinstance(a, bool) or isinstance(b, bool):
        return False
    if type(a) is not type(b):
        return False
    return a == b


POOL = [b'"', b"'", b"\\", b"[", b"]", b"{", b"}", b".", b"=", b"#", b"\n", b"\r", b"\r\n", b"\t", b" ",
        b"\x00", b"\x01", b"\x7f", b"\xff", b"\xc3", b"\xc3\xa9", b"0", b"1", b"_", b"-", b"+", b"e", b"x",
        b"0x", b'"""', b"'''", b",", b"u", b"\\u", b"\\U", b"\\u00e9", b"true", b"1.5", b"\xef\xbb\xbf", b":"]


def mutate(rng, data):
    data = bytearray(data)
    for _ in range(rng.randint(1, 4)):
        op = rng.randrange(5)
        pos = rng.randint(0, len(data)) if data else 0
        if op == 0 and data:
            del data[min(pos, len(data) - 1)]
        elif op == 1:
            data[pos:pos] = rng.choice(POOL)
        elif op == 2 and data:
            data[min(pos, len(data) - 1)] = rng.randrange(256)
        elif op == 3 and data:
            # duplicate a line
            lines = bytes(data).split(b"\n")
            i = rng.randrange(len(lines))
            lines.insert(i, lines[i])
            data = bytearray(b"\n".join(lines))
        else:
            data[pos:pos] = rng.choice(POOL) * rng.randint(1, 3)
    return bytes(data)


def differential(name, data, rec):
    """The disagreements of the reader's record `rec` with tomllib on `data`, and which way they went."""
    ours_ok = rec["status"] == "ok"
    theirs = toml_view(data)
    if ours_ok:
        if theirs is None:
            return [f"{name}: reader accepted what tomllib rejects"], "both accept"
        if set(theirs) != set(rec["entries"]) or not all(same_value(theirs[k], rec["entries"][k]) for k in theirs):
            return [f"{name}: values differ: tomllib={theirs!r} reader={rec['entries']!r}"], "both accept"
        return [], "both accept"
    if theirs is not None:
        if rec["status"] != "unsupported":
            return [f"{name}: tomllib accepts, reader says {rec['status']} ({rec['message']})"], "declined as unsupported"
        return [], "declined as unsupported"
    return [], "both reject"


STATUSES = ("ok", "unsupported", "syntax_error", "duplicate_key")


def corpus_files(config):
    return sorted(Path(config.getoption("--corpus")).glob("*.toml"))


def pytest_generate_tests(metafunc):
    if "corpus_file" in metafunc.fixturenames:
        files = corpus_files(metafunc.config)
        metafunc.parametrize("corpus_file", files, ids=[f.name for f in files])


@pytest.fixture(scope="module")
def dump(request):
    return request.config.getoption("--dump")


@pytest.fixture(scope="module")
def corpus(request, dump):
    """{path: (bytes, the reader's record)} for every corpus file, from one batched run of the dump."""
    files = corpus_files(request.config)
    assert files, "empty corpus"
    return {f: (f.read_bytes(), rec) for f, rec in zip(files, run_dump(dump, files))}


def test_corpus_file(corpus_file, corpus):
    data, rec = corpus[corpus_file]
    expect = next((s for s in STATUSES if corpus_file.name.startswith(s + "_")), None)
    assert expect is not None, "corpus file name does not start with an expected status"
    assert rec["status"] == expect, f"expected {expect}, got {rec['status']} ({rec['message']})"
    failures, _ = differential(corpus_file.name, data, rec)
    assert not failures, failures


def test_mutants(request, corpus, dump, tmp_path):
    """Seeded mutations of every corpus file agree with tomllib in the three ways above."""
    mutants = request.config.getoption("--mutants")
    work = request.config.getoption("--work") or tmp_path
    work.mkdir(parents=True, exist_ok=True)
    datas = [data for data, _ in corpus.values()]
    rng = random.Random(0xB1A5)
    files, contents = [], []
    for n in range(mutants):
        data = mutate(rng, datas[n % len(datas)])
        p = work / f"m{n}.toml"
        p.write_bytes(data)
        files.append(p)
        contents.append(data)
    failures, counts = [], {"both accept": 0, "declined as unsupported": 0, "both reject": 0}
    for p, data, rec in zip(files, contents, run_dump(dump, files)):
        found, way = differential(f"mutant {p.name} {data!r}", data, rec)
        failures += found
        counts[way] += 1
        p.unlink()
    print(f"{mutants} mutants; {counts}")
    assert not failures, f"{len(failures)} failures:\n" + "\n".join(failures[:40])
