#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
#
# LAPACK test suite gate on Linux aarch64 for the C_LAPACK baseline: cross-build
# the reference drivers (gfortran) in an amd64 Debian container and run them
# under qemu-aarch64-static against the aarch64 C_LAPACK baseline that
# baseline_aarch64.sh leaves in the cache. Known failures:
# ext/baseline/lapack/known_failures/linux-aarch64/c_lapack.txt. The Flang
# default is gated by lapack_aarch64_flang.sh. From the repo
# root:
#
#   docker run --rm --ulimit core=0 --network host --cpuset-cpus=0-7 \
#     -e HOST_UID=$(id -u) -e HOST_GID=$(id -g) \
#     -v "$PWD":/src:ro -v ~/.cache/blasius:/cache \
#     -v /usr/bin/qemu-aarch64-static:/qemu/qemu-aarch64-static:ro \
#     debian:trixie-slim bash /src/tools/ci/lapack_aarch64.sh
#
# Run baseline_aarch64.sh first (it builds /cache/baseline/aarch64-tests, whose
# lib/blasius holds the baseline). Emulation is slow: expect the whole suite to
# take on the order of an hour on 8 physical cores. LAPACK_CTEST_ARGS narrows
# it, e.g. LAPACK_CTEST_ARGS="-R lp64_xlintstd". BLASIUS_AARCH64_LAPACK=Fortran
# with BLASIUS_AARCH64_BUILD_DIR (the baseline_aarch64.sh build tree, under the
# /cache mount) gates a Fortran baseline built with the toolchain's
# aarch64-linux-gnu-gfortran instead; the gate's tree is then
# <build dir>-lapack.
set -euo pipefail
ulimit -c 0
LAPACK=${BLASIUS_AARCH64_LAPACK:-C}
BASELINE_TREE=${BLASIUS_AARCH64_BUILD_DIR:-/cache/baseline/aarch64-tests}
B=/cache/baseline/aarch64-lapack
[ "$LAPACK" = Fortran ] && B=${BASELINE_TREE}-lapack
trap 'chown -R "${HOST_UID:-0}:${HOST_GID:-0}" "$B"' EXIT
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null
# binutils: readelf for the prebuilt baseline's closure scan (lgpl_deps.cmake).
apt-get install -y -qq --no-install-recommends gcc-aarch64-linux-gnu gfortran-aarch64-linux-gnu \
    libc6-dev-arm64-cross binutils-aarch64-linux-gnu binutils cmake ninja-build python3 \
    ca-certificates >/dev/null

BASELINE=$BASELINE_TREE/lib/blasius
[ -f "$BASELINE/libblasius_openblas_lp64.so" ] || { echo "run baseline_aarch64.sh first" >&2; exit 1; }
# The drivers' compile is the long part; 8 jobs, never nproc. qemu has no real
# CPU model behind it, so OpenBLAS's kernel choice is pinned.
JOBS="${BLASIUS_BASELINE_JOBS:-8}"
cmake -S /src/ext/baseline -B "$B" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=/src/tools/ci/aarch64-linux-gnu.cmake \
    -DFETCHCONTENT_BASE_DIR=/cache/baseline/src/aarch64 \
    -DBLASIUS_BASELINE_DIR="$BASELINE" \
    -DBLASIUS_LAPACK_FLAVOUR="$LAPACK" \
    -DBLASIUS_FORTRAN_COMPILER=gfortran \
    -DBLASIUS_LAPACK_TESTS=ON \
    "-DBLASIUS_LAPACK_TEST_ENVIRONMENT=OPENBLAS_CORETYPE=NEOVERSEN1;OPENBLAS_NUM_THREADS=1" \
    -DBLASIUS_LAPACK_TEST_TIMEOUT=14400
cmake --build "$B" --parallel "$JOBS"
START=$(date +%s)
# shellcheck disable=SC2086
ctest --test-dir "$B" --output-on-failure --parallel "$JOBS" -L lapack ${LAPACK_CTEST_ARGS:-}
echo "aarch64 qemu LAPACK suite wall time: $(( $(date +%s) - START )) s"
