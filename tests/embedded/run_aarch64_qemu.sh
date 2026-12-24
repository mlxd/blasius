#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
#
# The static embedded Shipped baseline on Linux aarch64:
# cross-build BLASius with BLASIUS_SHARED=OFF (embedded by default) in an
# amd64 Debian container, then build the out-of-tree Consumer against the
# install and run it under qemu-aarch64-static, through
# tests/embedded/embedded_check.cmake -DMODE=static. From the repo root:
#
#   tests/embedded/run_aarch64_qemu.sh
#
# The baseline has C_LAPACK: the container has no Flang, the default compiler of
# Fortran LAPACK here.
#
# The nested build and the OpenBLAS source persist under ~/.cache/blasius
# (/cache in the container), so a rerun only rebuilds what changed. Jobs are
# fixed at 8 and the container is pinned to cores 0-7 (physical cores only).
# On real aarch64 hardware use the ordinary build and `ctest -L embedded`.
set -euo pipefail

if [[ "${1:-}" != "--inside" ]]; then
    src=$(cd "$(dirname "$0")/../.." && pwd)
    qemu=${QEMU_AARCH64:-/usr/bin/qemu-aarch64-static}
    mkdir -p "$HOME/.cache/blasius/baseline"
    exec docker run --rm --ulimit core=0 --network host --cpuset-cpus=0-7 \
        -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" \
        -v "$src":/src:ro -v "$HOME/.cache/blasius":/cache \
        -v "$qemu":/qemu/qemu-aarch64-static:ro \
        debian:trixie-slim bash /src/tests/embedded/run_aarch64_qemu.sh --inside
fi

ulimit -c 0 # qemu writes a large core per crash
trap 'chown -R "${HOST_UID:-0}:${HOST_GID:-0}" /cache/baseline/aarch64-embedded' EXIT
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null
apt-get install -y -qq --no-install-recommends \
    python3 gcc-aarch64-linux-gnu g++-aarch64-linux-gnu binutils-aarch64-linux-gnu libc6-dev-arm64-cross \
    cmake ninja-build git ca-certificates >/dev/null

W=/cache/baseline/aarch64-embedded
mkdir -p "$W"
# The fake Active provider for the Gap check.
aarch64-linux-gnu-gcc -O2 -shared -fPIC -DGAP_ROLE_ACTIVE=1 \
    -o "$W/libtest_gap_provider_active.so" /src/src/mgr/test_gap_provider.c

# As tools/ci/baseline_aarch64.sh: OpenBLAS 0.3.34's cross CMake cannot build
# ARMV9SME, so the emulated check leaves it out of DYNAMIC_LIST.
FLAGS="BUILD_LAPACK_DEPRECATED=ON;BUILD_RELAPACK=OFF;DYNAMIC_OLDER=OFF;NO_AFFINITY=ON;NO_WARMUP=ON"
FLAGS="$FLAGS;DYNAMIC_LIST=CORTEXA53|CORTEXA57|THUNDERX|THUNDERX2T99|TSV110|EMAG8180|NEOVERSEN1|THUNDERX3T110|NEOVERSEV1|NEOVERSEN2|ARMV8SVE|A64FX"

OPENBLAS_SRC=""
if [[ -d /cache/baseline/src/aarch64/openblas-src ]]; then
    OPENBLAS_SRC=/cache/baseline/src/aarch64/openblas-src
fi

# qemu has no real CPU model behind it: pin OpenBLAS's kernel choice.
cmake -DMODE=static -DSRC_DIR=/src -DWORK_DIR="$W" \
    -DCC=aarch64-linux-gnu-gcc -DCXX=aarch64-linux-gnu-g++ \
    -DTOOLCHAIN_FILE=/src/tools/ci/aarch64-linux-gnu.cmake \
    "-DEMULATOR=/qemu/qemu-aarch64-static;-L;/usr/aarch64-linux-gnu" \
    "-DOPENBLAS_FLAGS=$FLAGS" -DLAPACK_FLAVOUR=C \
    -DOPENBLAS_SRC="$OPENBLAS_SRC" \
    -DGAP_PROVIDER="$W/libtest_gap_provider_active.so" \
    -DNM=aarch64-linux-gnu-nm -DREADELF=aarch64-linux-gnu-readelf -DSTRIP=aarch64-linux-gnu-strip \
    "-DRUN_ENV=OPENBLAS_CORETYPE=NEOVERSEN1;OPENBLAS_NUM_THREADS=2" \
    -P /src/tests/embedded/embedded_check.cmake
aarch64-linux-gnu-readelf -h "$W/consumer/app" | grep Machine
