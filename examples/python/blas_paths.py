#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Discover BLAS/LAPACK providers on this machine and report how BLASius reaches them.

Three kinds of provider are found:

  wheel-bundled   numpy and scipy ship private OpenBLAS builds, renamed so they
                  cannot collide with a system BLAS. This renaming is the
                  motivating case for BLASius' prefix/suffix support.
  pip-installed   `pip install mkl` drops oneMKL's libraries in <prefix>/lib.
                  One library serves both index widths.
  system          whatever the distribution or an oneAPI install provides.

The symbol mangling is determined by dlsym-probing each library rather than by
parsing file names, so what is reported is what the loader will actually see.
A library can expose several manglings at once (oneMKL exposes both the LP64
`cblas_dgemm` and the ILP64 `cblas_dgemm_64` entry points), so each provider is
reported as a list of variants — one per index width.

Usage:
    python blas_paths.py                        # table of everything found
    python blas_paths.py --json                 # machine-readable
    python blas_paths.py --env scipy            # shell exports, first variant
    python blas_paths.py --env mkl --width ilp64
    python blas_paths.py --list                 # provider names, one per line
"""

from __future__ import annotations

import argparse
import ctypes
import ctypes.util
import importlib.util
import json
import os
import pathlib
import shlex
import sys

# (prefix, suffix) pairs to probe for. Every match is reported, so order here
# only affects presentation.
MANGLINGS = (
    ("scipy_", ""),  # scipy-openblas32 wheel
    ("scipy_", "64_"),  # scipy-openblas64 wheel
    ("", ""),  # stock OpenBLAS / netlib / oneMKL LP64
    ("", "64_"),  # OpenBLAS built with SYMBOLSUFFIX=64_
    ("", "_64"),  # LAPACK >= 3.12 "64" API; oneMKL ILP64 entry points
)

# Suffixes that imply 64-bit indices.
ILP64_SUFFIXES = ("64_", "_64")

PROBE_SYMBOL = "cblas_dgemm"

# Thread-control entry points BLASius detects, in the order and with the
# mangling rule it uses (dispatch_table.cpp: OpenBLAS control symbols follow the
# provider's own mangling; MKL and OpenMP symbols are never mangled).
THREAD_PROBES = (
    ("openblas_set_num_threads", True),
    ("MKL_Set_Num_Threads", False),
    ("mkl_set_num_threads", False),
    ("omp_set_num_threads", False),
)

# Where a system oneMKL usually lives. MKLROOT is checked first.
MKL_SYSTEM_GLOBS = (
    "/opt/intel/oneapi/mkl/*/lib/libmkl_rt.so*",
    "/opt/intel/oneapi/mkl/*/lib/intel64/libmkl_rt.so*",
    "/opt/intel/mkl/lib/intel64/libmkl_rt.so*",
    "/usr/lib*/libmkl_rt.so*",
)


# ---------------------------------------------------------------- discovery


def wheel_libs(package: str) -> list[pathlib.Path]:
    """BLAS shared objects vendored alongside an installed package.

    auditwheel (Linux) relocates dependencies into a sibling ``<pkg>.libs``
    directory; delocate (macOS) puts them in ``<pkg>/.dylibs``.
    """
    spec = importlib.util.find_spec(package)
    if spec is None or not spec.submodule_search_locations:
        return []
    pkg_dir = pathlib.Path(spec.submodule_search_locations[0])

    found: list[pathlib.Path] = []
    for directory in (pkg_dir.parent / f"{package}.libs", pkg_dir / ".dylibs"):
        if directory.is_dir():
            for pattern in ("*openblas*.so*", "*openblas*.dylib", "*blis*.so*"):
                found.extend(sorted(directory.glob(pattern)))
    return found


def pip_mkl_libs() -> list[pathlib.Path]:
    """oneMKL installed with `pip install mkl`.

    The wheel ships no importable package — the libraries land directly in
    <sys.prefix>/lib, and the soname carries a version (libmkl_rt.so.3 for
    oneMKL 2026), so there is no plain libmkl_rt.so. The examples hand over the
    full path; the provider word `mkl` finds it too, when MKLROOT is
    <sys.prefix>.
    """
    libdir = pathlib.Path(sys.prefix) / "lib"
    return sorted(libdir.glob("libmkl_rt.so*")) + sorted(libdir.glob("libmkl_rt*.dylib"))


def system_mkl_libs() -> list[pathlib.Path]:
    found: list[pathlib.Path] = []

    mklroot = os.environ.get("MKLROOT")
    if mklroot:
        found.extend(sorted(pathlib.Path(mklroot).glob("lib/**/libmkl_rt.so*")))

    for pattern in MKL_SYSTEM_GLOBS:
        found.extend(sorted(pathlib.Path("/").glob(pattern.lstrip("/"))))

    soname = ctypes.util.find_library("mkl_rt")
    if soname:
        found.append(pathlib.Path(soname))

    # De-duplicate while keeping order.
    seen: set[str] = set()
    unique: list[pathlib.Path] = []
    for path in found:
        key = str(path)
        if key not in seen:
            seen.add(key)
            unique.append(path)
    return unique


def system_openblas_libs() -> list[pathlib.Path]:
    found = []
    for name in ("openblas", "openblas64_", "cblas"):
        soname = ctypes.util.find_library(name)
        if soname:
            found.append(pathlib.Path(soname))
    return found


# ------------------------------------------------------------------- probing


def probe(path: pathlib.Path) -> dict | None:
    """dlopen the library and record every symbol mangling it exposes."""
    try:
        handle = ctypes.CDLL(str(path), mode=ctypes.RTLD_LOCAL)
    except OSError as exc:  # missing transitive dep, wrong arch, ...
        print(f"warning: cannot dlopen {path}: {exc}", file=sys.stderr)
        return None

    variants = []
    for prefix, suffix in MANGLINGS:
        if not hasattr(handle, f"{prefix}{PROBE_SYMBOL}{suffix}"):
            continue
        thread_api = next(
            (
                name
                for name, mangle in THREAD_PROBES
                if hasattr(handle, f"{prefix}{name}{suffix}" if mangle else name)
            ),
            None,
        )
        variants.append(
            {
                "prefix": prefix,
                "suffix": suffix,
                "index_width": "ilp64" if suffix in ILP64_SUFFIXES else "lp64",
                "thread_api": thread_api,
            }
        )
    if not variants:
        return None
    return {"path": str(path), "variants": variants}


def discover() -> dict[str, dict]:
    """Named providers, best candidate per name."""
    sources: list[tuple[str, list[pathlib.Path]]] = [
        ("scipy", wheel_libs("scipy")),
        ("numpy", wheel_libs("numpy")),
        ("mkl", pip_mkl_libs()),
        ("mkl-system", system_mkl_libs()),
        ("openblas-system", system_openblas_libs()),
    ]

    providers: dict[str, dict] = {}
    for name, candidates in sources:
        for lib in candidates:
            info = probe(lib)
            if info is not None:
                providers[name] = info
                break  # first library that answers wins
    return providers


# ------------------------------------------------------------------- output


def pick_variant(info: dict, width: str | None) -> dict | None:
    if width is None:
        return info["variants"][0]
    return next((v for v in info["variants"] if v["index_width"] == width), None)


def env_block(info: dict, variant: dict) -> str:
    """Shell-quoted assignments, safe to `eval` (paths can contain spaces)."""
    values = {
        "BLASIUS_BLAS_LIB": info["path"],
        "BLASIUS_BLAS_PREFIX": variant["prefix"],
        "BLASIUS_BLAS_SUFFIX": variant["suffix"],
        "BLASIUS_INDEX_WIDTH": variant["index_width"],
    }
    return "\n".join(f"{k}={shlex.quote(v)}" for k, v in values.items())


def print_table(providers: dict[str, dict]) -> None:
    for name, info in providers.items():
        print(name)
        print(f"  library    {info['path']}")
        for variant in info["variants"]:
            symbol = f"{variant['prefix']}{PROBE_SYMBOL}{variant['suffix']}"
            thread_api = variant["thread_api"] or "-"
            print(f"  {variant['index_width']:<9}{symbol:<26} threads: {thread_api}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--json", action="store_true", help="emit JSON")
    parser.add_argument("--list", action="store_true", help="emit provider names only")
    parser.add_argument("--env", metavar="PROVIDER", help="emit BLASIUS_* assignments for one provider")
    parser.add_argument("--width", choices=("lp64", "ilp64"), help="index width to select with --env")
    args = parser.parse_args()

    providers = discover()

    if args.env:
        info = providers.get(args.env)
        if info is None:
            print(f"error: no provider named '{args.env}'", file=sys.stderr)
            return 1
        variant = pick_variant(info, args.width)
        if variant is None:
            print(f"error: '{args.env}' exposes no {args.width} variant", file=sys.stderr)
            return 1
        print(env_block(info, variant))
        return 0

    if args.list:
        print("\n".join(providers))
        return 0

    if args.json:
        print(json.dumps(providers, indent=2))
        return 0

    if not providers:
        print("No BLAS provider found.")
        return 1
    print_table(providers)
    return 0


if __name__ == "__main__":
    sys.exit(main())
