#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
#
# Cross-builds the isolation tests for aarch64 and runs them through CTest
# under qemu-aarch64-static. Run from the repository root on an x86_64 host:
#
#   src/isolation/tests/run_aarch64_qemu.sh
#
# Docker runs an amd64 debian:trixie-slim container (--network host, for the
# packages and Catch2) with the source mounted read-only; the build lives
# inside the container. `--platform linux/arm64` is not needed: binaries run
# under the host's qemu-aarch64-static, mounted in. On real aarch64 hardware
# use the ordinary build and `ctest -R isolation` instead.
# The build has no Shipped baseline, which would need Flang. oneMKL has no
# aarch64 build, so its three tests are skipped.
set -euo pipefail

if [[ "${1:-}" != "--inside" ]]; then
    src=$(cd "$(dirname "$0")/../../.." && pwd)
    qemu=${QEMU_AARCH64:-/usr/bin/qemu-aarch64-static}
    exec docker run --rm --ulimit core=0 --network host \
        -v "$src":/src:ro -v "$qemu":/qemu/qemu-aarch64-static:ro \
        debian:trixie-slim bash /src/src/isolation/tests/run_aarch64_qemu.sh --inside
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
cmake --build /build -j8 --target blasius_isolation_tests blasius_isolation_mkl_bench
ctest --test-dir /build -j8 -R isolation --output-on-failure
