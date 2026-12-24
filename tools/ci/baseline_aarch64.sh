#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
#
# C_LAPACK Shipped baseline on Linux aarch64 (the C fallback; the default is
# Fortran+Flang, tools/ci/lapack_aarch64_flang.sh): cross-build with gcc in an
# amd64 Debian container, run the baseline tests under qemu-aarch64-static.
# From the repo root:
#
#   docker run --rm --ulimit core=0 --network host \
#     -e HOST_UID=$(id -u) -e HOST_GID=$(id -g) \
#     -v "$PWD":/src:ro -v ~/.cache/blasius:/cache \
#     -v /usr/bin/qemu-aarch64-static:/qemu/qemu-aarch64-static:ro \
#     debian:trixie-slim bash /src/tools/ci/baseline_aarch64.sh
#
# The build tree persists under the cache mount, so a rerun only rebuilds what
# changed. Jobs: BLASIUS_BASELINE_JOBS (default 8); pin the container with
# --cpuset-cpus=0-7 to keep to physical cores. BLASIUS_AARCH64_LAPACK=Fortran
# builds Fortran LAPACK with the toolchain's aarch64-linux-gnu-gfortran instead
# (a gfortran not named exactly gfortran: fortran.cmake passes its flags by
# compiler ID); use it with
# its own BLASIUS_AARCH64_BUILD_DIR.
set -euo pipefail
ulimit -c 0
trap 'chown -R "${HOST_UID:-0}:${HOST_GID:-0}" /cache/baseline' EXIT
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null
LAPACK=${BLASIUS_AARCH64_LAPACK:-C}
EXTRA=()
[ "$LAPACK" = Fortran ] && EXTRA=(gfortran-aarch64-linux-gnu binutils)  # binutils: native readelf for the closure scan
apt-get install -y -qq --no-install-recommends gcc-aarch64-linux-gnu libc6-dev-arm64-cross \
    binutils-aarch64-linux-gnu cmake ninja-build python3 ca-certificates "${EXTRA[@]}" >/dev/null

# BLASIUS_AARCH64_BUILD_DIR (under the /cache mount) picks another build tree.
B=${BLASIUS_AARCH64_BUILD_DIR:-/cache/baseline/aarch64-tests}
# OpenBLAS 0.3.34's CMake, when cross-compiling, gives ARMV9SME
# DGEMM_UNROLL_N=4 (prebuild.cmake) but ships only the sve_v2x8 kernels, so
# that core fails to build. Native builds run getarch and are unaffected. The
# emulated check leaves ARMV9SME out; the rest is the default flag list.
FLAGS="BUILD_LAPACK_DEPRECATED=ON;BUILD_RELAPACK=OFF;DYNAMIC_OLDER=OFF;NO_AFFINITY=ON;NO_WARMUP=ON"
FLAGS="$FLAGS;DYNAMIC_LIST=CORTEXA53|CORTEXA57|THUNDERX|THUNDERX2T99|TSV110|EMAG8180|NEOVERSEN1|THUNDERX3T110|NEOVERSEV1|NEOVERSEN2|ARMV8SVE|A64FX"
cmake -S /src/ext/baseline -B "$B" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=/src/tools/ci/aarch64-linux-gnu.cmake \
    -DFETCHCONTENT_BASE_DIR=/cache/baseline/src/aarch64 \
    -DBLASIUS_LAPACK_FLAVOUR="$LAPACK" \
    -DBLASIUS_BASELINE_TESTS=ON \
    "-DBLASIUS_OPENBLAS_FLAGS=${FLAGS}" \
    -DBLASIUS_BASELINE_JOBS="${BLASIUS_BASELINE_JOBS:-8}"
cmake --build "$B" --parallel "${BLASIUS_BASELINE_JOBS:-8}"
# qemu has no real CPU model behind it: pin OpenBLAS's kernel choice. The
# build-flags test sets its own thread count (4) and checks that a dgemm runs
# on more than one thread under qemu.
OPENBLAS_CORETYPE=NEOVERSEN1 OPENBLAS_NUM_THREADS=2 \
    ctest --test-dir "$B" --output-on-failure -V -R blasius_baseline_build_flags
OPENBLAS_CORETYPE=NEOVERSEN1 OPENBLAS_NUM_THREADS=2 \
    ctest --test-dir "$B" --output-on-failure -E 'blasius_baseline_cache|blasius_baseline_build_flags'
for w in lp64 ilp64; do
    f="$B/lib/blasius/libblasius_openblas_$w.so"
    printf '%s: %s bytes, gzipped %s bytes, stripped %s bytes\n' "$w" "$(stat -c %s "$f")" \
        "$(gzip -c "$f" | wc -c)" \
        "$(aarch64-linux-gnu-strip -o /tmp/s.so "$f" && stat -c %s /tmp/s.so)"
done
