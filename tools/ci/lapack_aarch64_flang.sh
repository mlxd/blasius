#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Linux aarch64 Shipped baseline with LLVM Flang (the linux-aarch64 default,
# ADR 0011): cross-build both widths with the host's LLVM, then run the baseline
# tests and the LAPACK gate under qemu-aarch64-static. On the host, from the
# repo root, after tools/ci/aarch64_llvm_setup.sh:
#
#   tools/ci/lapack_aarch64_flang.sh <setup dir>/aarch64-llvm.cmake <build dir>
#
# The gate's known failures are ext/baseline/lapack/known_failures/
# linux-aarch64/fortran_flang.txt. A rerun only rebuilds what changed.
# FETCHCONTENT_SOURCE_DIR_BLASIUS_OPENBLAS (environment) points at a local
# OpenBLAS source; CTEST_ARGS narrows the run (e.g. "-L lapack -R lp64_xlintstd").
# Expect about 20 minutes to build and 15 to run the gate on 8 physical cores.
set -eu
ulimit -c 0
[ $# -eq 2 ] || { echo "usage: $0 <toolchain file> <build dir>" >&2; exit 2; }
TC=$(cd "$(dirname "$1")" && pwd)/$(basename "$1") B=$2
JOBS=${BLASIUS_BASELINE_JOBS:-8}
# As tools/ci/baseline_aarch64.sh: OpenBLAS 0.3.34's CMake cross build can't
# build ARMV9SME, so the default flags plus the aarch64 core list without it.
FLAGS="BUILD_LAPACK_DEPRECATED=ON;BUILD_RELAPACK=OFF;DYNAMIC_OLDER=OFF;NO_AFFINITY=ON;NO_WARMUP=ON"
FLAGS="$FLAGS;DYNAMIC_LIST=CORTEXA53|CORTEXA57|THUNDERX|THUNDERX2T99|TSV110|EMAG8180|NEOVERSEN1|THUNDERX3T110|NEOVERSEV1|NEOVERSEN2|ARMV8SVE|A64FX"
set --
if [ -n "${FETCHCONTENT_SOURCE_DIR_BLASIUS_OPENBLAS:-}" ]; then
    set -- "-DFETCHCONTENT_SOURCE_DIR_BLASIUS_OPENBLAS=$FETCHCONTENT_SOURCE_DIR_BLASIUS_OPENBLAS"
fi
cmake -S ext/baseline -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" "$@" \
    -DBLASIUS_BASELINE_TESTS=ON -DBLASIUS_LAPACK_TESTS=ON \
    "-DBLASIUS_OPENBLAS_FLAGS=$FLAGS" -DBLASIUS_BASELINE_JOBS="$JOBS" \
    "-DBLASIUS_LAPACK_TEST_ENVIRONMENT=OPENBLAS_CORETYPE=NEOVERSEN1;OPENBLAS_NUM_THREADS=1" \
    -DBLASIUS_LAPACK_TEST_TIMEOUT=14400
taskset -c 0-7 cmake --build "$B" --parallel "$JOBS"
START=$(date +%s)
# qemu has no real CPU model behind it: OpenBLAS's kernel choice is pinned.
# shellcheck disable=SC2086
OPENBLAS_CORETYPE=NEOVERSEN1 taskset -c 0-7 ctest --test-dir "$B" --output-on-failure \
    --parallel "$JOBS" -E blasius_baseline_cache ${CTEST_ARGS:-}
echo "aarch64 qemu run wall time: $(( $(date +%s) - START )) s"
