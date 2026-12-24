#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Write libFuzzer seeds for fuzz_spec_toml from the test corpora.

usage: make_fuzz_seeds.py <corpus dir> <output dir>

The first byte of a seed picks the parser: 0 for the provider spec, 1 for TOML.
"""
import sys
from pathlib import Path

corpus, out = Path(sys.argv[1]), Path(sys.argv[2])
out.mkdir(parents=True, exist_ok=True)
n = 0
for line in (corpus / "provider_spec.corpus").read_text(encoding="utf-8").splitlines():
    if not line or line.startswith("#"):
        continue
    parts = line.split("\t", 1)
    text = parts[1] if len(parts) > 1 else ""  # no tab: empty text
    (out / f"spec{n:03d}").write_bytes(b"\x00" + text.encode("utf-8"))
    n += 1
for path in sorted((corpus / "toml").glob("*.toml")):
    (out / f"toml_{path.stem}").write_bytes(b"\x01" + path.read_bytes())
    n += 1
print(f"{n} seeds in {out}")
