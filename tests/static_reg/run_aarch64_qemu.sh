#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
#
# Cross-builds the static link fixtures for aarch64 and runs
# them through CTest under qemu-aarch64-static. Run from the repository root
# on an x86_64 host:
#
#   tests/static_reg/run_aarch64_qemu.sh
#
# Same container recipe as tests/isolation/run_aarch64_qemu.sh, plus lld for
# the no-whole-archive check. The build has no Shipped baseline
# (BLASIUS_BASELINE_LINK=none): the fixtures bring their own Baseline
# provider. The consumer_* and regen_twice tests are host-only and are not
# registered in a cross build. On real aarch64 hardware use the ordinary
# build and `ctest -L static_reg` instead.
set -euo pipefail

if [[ "${1:-}" != "--inside" ]]; then
    src=$(cd "$(dirname "$0")/../.." && pwd)
    qemu=${QEMU_AARCH64:-/usr/bin/qemu-aarch64-static}
    exec docker run --rm --ulimit core=0 --network host \
        -v "$src":/src:ro -v "$qemu":/qemu/qemu-aarch64-static:ro \
        debian:trixie-slim bash /src/tests/static_reg/run_aarch64_qemu.sh --inside
fi

ulimit -c 0 # qemu writes a large core per crash
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null
apt-get install -y -qq --no-install-recommends \
    python3 gcc-aarch64-linux-gnu g++-aarch64-linux-gnu lld cmake ninja-build git ca-certificates >/dev/null

cmake -S /src -B /build -G Ninja -DBLASIUS_TESTS=ON -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
    -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++ \
    "-DCMAKE_CROSSCOMPILING_EMULATOR=/qemu/qemu-aarch64-static;-L;/usr/aarch64-linux-gnu" \
    -DBLASIUS_BASELINE_LINK=none -DBLASIUS_TEST_MKL_RT= >/dev/null
cmake --build /build -j8 --target \
    static_reg_app static_reg_nowhole_bfd static_reg_nowhole_lld static_cons static_cons_noexclude \
    static_reg_loadable static_reg_baseline static_reg_static_lib
aarch64-linux-gnu-readelf -h /build/tests/static_reg/static_reg_app | grep Machine
ctest --test-dir /build -j8 -L static_reg -LE 'package|provider|presets' --output-on-failure
