#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Build and repair the meson-python Consumer wheel:
#
#   build-wheel.sh <project dir> <output dir>
#
# `python` on PATH is the interpreter the wheel is for; pip's own configuration
# (PIP_NO_INDEX, PIP_FIND_LINKS) says where the requirements come from.
#
# meson finds blasius through pkg-config, so blasius has to be installed before
# the build starts, at a path PKG_CONFIG_PATH can name. The project's
# build-system.requires go into this Python, PKG_CONFIG_PATH is
# blasius.get_pkgconfig_dir(), and the wheel builds without build isolation.
# Repair then leaves libblasius out of the wheel: the extension finds the blasius
# wheel's copy through its rpath.
#
# Linux runs in the manylinux_2_28 image (tests/wheels/wheels_check.py). The
# macOS branch is run by hand, as a release check (docs/WHEELS.md).
set -eu
project=$1
out=$2
mkdir -p "$out/unrepaired"

python -c 'import sys, tomllib; print("\n".join(tomllib.load(open(sys.argv[1], "rb"))["build-system"]["requires"]))' \
    "$project/pyproject.toml" >"$out/build-requires.txt"
python -m pip install -r "$out/build-requires.txt"

PKG_CONFIG_PATH=$(python -c 'import blasius; print(blasius.get_pkgconfig_dir())')
export PKG_CONFIG_PATH
echo "PKG_CONFIG_PATH=$PKG_CONFIG_PATH"
pkg-config --cflags --libs blasius

python -m pip wheel -v --no-build-isolation --no-deps -w "$out/unrepaired" "$project"

case $(uname -s) in
Linux)
    auditwheel repair --exclude libblasius.so.0.2 -w "$out" "$out"/unrepaired/*.whl
    ;;
Darwin)
    # delocate still resolves the @rpath dependency it leaves out: the blasius lib
    # dir goes on DYLD_LIBRARY_PATH.
    python -m pip install delocate
    DYLD_LIBRARY_PATH=$(python -c 'import blasius; print(blasius.get_lib_dir())') \
        delocate-wheel --exclude libblasius --require-archs "$(uname -m)" -w "$out" -v "$out"/unrepaired/*.whl
    ;;
*)
    echo "build-wheel.sh: no repair step for $(uname -s)" >&2
    exit 1
    ;;
esac
