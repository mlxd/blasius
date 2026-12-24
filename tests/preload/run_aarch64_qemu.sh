#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
#
# Cross-builds the `preload` provider source tests for
# aarch64 and runs them through CTest under qemu-aarch64-static. Run from the
# repository root on an x86_64 host:
#
#   tests/preload/run_aarch64_qemu.sh
#
# Same container recipe as tests/bypass/run_aarch64_qemu.sh. The build has no
# Shipped baseline (BLASIUS_BASELINE_LINK=none): the swap fixtures are the
# Baseline providers. LD_PRELOAD reaches the guest loader (and the `named`
# source, which reads it) through qemu's environment. On real aarch64 hardware
# use the ordinary build and `ctest -L preload` instead.
set -euo pipefail

if [[ "${1:-}" != "--inside" ]]; then
    src=$(cd "$(dirname "$0")/../.." && pwd)
    qemu=${QEMU_AARCH64:-/usr/bin/qemu-aarch64-static}
    exec docker run --rm --ulimit core=0 --network host \
        -v "$src":/src:ro -v "$qemu":/qemu/qemu-aarch64-static:ro \
        debian:trixie-slim bash /src/tests/preload/run_aarch64_qemu.sh --inside
fi

ulimit -c 0 # qemu writes a large core per crash
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null
apt-get install -y -qq --no-install-recommends \
    python3 gcc-aarch64-linux-gnu g++-aarch64-linux-gnu cmake ninja-build git ca-certificates >/dev/null

cmake -S /src -B /build -G Ninja -DBLASIUS_TESTS=ON -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
    -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++ \
    "-DCMAKE_CROSSCOMPILING_EMULATOR=/qemu/qemu-aarch64-static;-L;/usr/aarch64-linux-gnu" \
    -DBLASIUS_BASELINE_LINK=none -DBLASIUS_TEST_MKL_RT= >/dev/null
cmake --build /build -j8 --target blasius_preload_test blasius_preload_test_override blasius_preload_unit pp_p32 pp_q32
aarch64-linux-gnu-readelf -h /build/tests/preload/blasius_preload_test | grep Machine
ctest --test-dir /build -j8 -L preload --output-on-failure
