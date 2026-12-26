#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Fail if the committed generated files differ from a fresh regeneration.

Copies the generators and their inputs to a scratch tree, runs each generator
there twice (determinism check) and compares the output with the committed
file. It never writes to the source tree: the other lint tests read it in
parallel, and an in-place regeneration leaves each output empty for a moment.
Run with /usr/bin/python3.
The public C headers' generator (tools/gen_c_headers.py)
runs with the tooling venv's Python, which holds libclang and clang-format:
pass --venv, or the default <repo>/.venv is used. It takes the libclang path;
codegen.c_headers_paths_agree checks that the reflection path prints the same.

The generator of the Fortran names also reads Reference-LAPACK (tools/ref_lapack.py):
--ref-lapack DIR names its source tree, and CTest passes the one CMake fetched.

  check_codegen.py [--venv DIR] [--ref-lapack DIR]
"""

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import ref_lapack  # noqa: E402

# Generators whose output is committed: small, or made with a tool a build can't ask for. The rest
# run in every configure (tools/generate_sources.py; tools/ci/test_generate_sources.py checks them).
GENERATORS = {
    # The Fortran name table and its trampolines, from netlib's BLAS and LAPACK: committed so that a
    # build without the Adapters needs no Reference-LAPACK.
    "tools/gen_fortran_names.py": ("include/blasius/fortran_functions.inc",
                                   "src/mgr/generated/fortran_routines.hpp",
                                   "src/mgr/generated/fortran_trampolines.inc"),
    # The public C headers, from the C++ declarations in include/blasius/abi/ (venv Python).
    "tools/gen_c_headers.py": tuple(f"include/blasius/blasius_{s}.h" for s in (
        "config", "gpu", "lapack_info", "provider_spec", "runtime", "sparse", "status", "types", "width")),
}
# Generators that need the tooling venv's Python rather than /usr/bin/python3.
VENV_GENERATORS = {"tools/gen_c_headers.py"}
# Generators that read Reference-LAPACK, outside the scratch tree.
REF_LAPACK_GENERATORS = {"tools/gen_fortran_names.py"}
# What the generators read, copied to the scratch tree. A generator finds its
# inputs and outputs from its own path, so it runs on the copy. A missing input
# fails the generator or shows as a difference, never a false pass.
INPUTS = ("tools", "include", "cmake", "src", "ext/ref-lapack.pin", ".clang-format")


def copy_inputs(dst: Path) -> None:
    for rel in INPUTS:
        src = ROOT / rel
        if src.is_dir():
            shutil.copytree(src, dst / rel, symlinks=True)
        else:
            (dst / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst / rel)


def run(tree: Path, script: str, venv: Path, ref: Path) -> None:
    python = str(venv / "bin" / "python") if script in VENV_GENERATORS else sys.executable
    extra = ["--ref-lapack", str(ref)] if script in REF_LAPACK_GENERATORS else []
    subprocess.check_call([python, str(tree / script), *extra], cwd=tree,
                          stdout=subprocess.DEVNULL)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--venv", type=Path, default=ROOT / ".venv", help="the tooling venv (default: <repo>/.venv)")
    ref_lapack.add_argument(ap)
    args = ap.parse_args()
    try:
        ref = ref_lapack.resolve(args.ref_lapack).resolve()
    except ref_lapack.RefLapackError as e:
        print(f"check_codegen: {e}", file=sys.stderr)
        return 1
    bad = []
    with tempfile.TemporaryDirectory(prefix="blasius-codegen-") as tmp:
        tree = Path(tmp)
        copy_inputs(tree)
        for script, rels in GENERATORS.items():
            run(tree, script, args.venv, ref)
            first = [(tree / r).read_bytes() for r in rels]
            run(tree, script, args.venv, ref)
            second = [(tree / r).read_bytes() for r in rels]
            if first != second:
                bad.append(f"{script}: non-deterministic output")
            for r, f in zip(rels, first):
                if f != (ROOT / r).read_bytes():
                    bad.append(f"{r}: differs from regenerated output ({script})")
    for msg in bad:
        print(f"check_codegen: {msg}", file=sys.stderr)
    if not bad:
        print("check_codegen: generated files up to date and deterministic")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
