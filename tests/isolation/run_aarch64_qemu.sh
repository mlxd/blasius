#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
#
# Cross-builds the provider load pipeline fixtures for aarch64 and runs them
# through CTest under qemu-aarch64-static (glibc allocator). Run from the
# repository root on an x86_64 host:
#
#   tests/isolation/run_aarch64_qemu.sh
#
# Same container recipe as src/isolation/tests/run_aarch64_qemu.sh. On real
# aarch64 hardware use the ordinary build and `ctest -L pipeline` instead.
set -euo pipefail

if [[ "${1:-}" != "--inside" ]]; then
    src=$(cd "$(dirname "$0")/../.." && pwd)
    qemu=${QEMU_AARCH64:-/usr/bin/qemu-aarch64-static}
    exec docker run --rm --ulimit core=0 --network host \
        -v "$src":/src:ro -v "$qemu":/qemu/qemu-aarch64-static:ro \
        debian:trixie-slim bash /src/tests/isolation/run_aarch64_qemu.sh --inside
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
    -DBLASIUS_BASELINE_LINK=none -DBLASIUS_TEST_MKL_RT= -DBLASIUS_TEST_OPENBLAS_SRC=/nonexistent >/dev/null
cmake --build /build -j8 --target blasius_pipeline_fixtures
ctest --test-dir /build -j8 -L pipeline -LE alloc --output-on-failure
