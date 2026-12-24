#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
#
# Cross-builds the Consumer-scan tests for aarch64 and runs
# them through CTest under qemu-aarch64-static. Run from the repository root
# on an x86_64 host:
#
#   tests/bypass/run_aarch64_qemu.sh
#
# Same container recipe as tests/static_reg/run_aarch64_qemu.sh. The build has
# no Shipped baseline (BLASIUS_BASELINE_LINK=none): the swap fixtures are the
# only providers. LD_PRELOAD reaches the guest loader through qemu's
# environment. Also prints the scan cost on a process with many objects
# (bench_consumer_scan over copies of the override Consumer). On real aarch64
# hardware use the ordinary build and `ctest -L bypass` instead.
set -euo pipefail

if [[ "${1:-}" != "--inside" ]]; then
    src=$(cd "$(dirname "$0")/../.." && pwd)
    qemu=${QEMU_AARCH64:-/usr/bin/qemu-aarch64-static}
    exec docker run --rm --ulimit core=0 --network host \
        -v "$src":/src:ro -v "$qemu":/qemu/qemu-aarch64-static:ro \
        debian:trixie-slim bash /src/tests/bypass/run_aarch64_qemu.sh --inside
fi

ulimit -c 0 # qemu writes a large core per crash
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null
apt-get install -y -qq --no-install-recommends \
    python3 gcc-aarch64-linux-gnu g++-aarch64-linux-gnu cmake ninja-build git ca-certificates >/dev/null

emu=(/qemu/qemu-aarch64-static -L /usr/aarch64-linux-gnu)
cmake -S /src -B /build -G Ninja -DBLASIUS_TESTS=ON -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
    -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++ \
    "-DCMAKE_CROSSCOMPILING_EMULATOR=/qemu/qemu-aarch64-static;-L;/usr/aarch64-linux-gnu" \
    -DBLASIUS_BASELINE_LINK=none -DBLASIUS_TEST_MKL_RT= >/dev/null
cmake --build /build -j8 --target blasius_bypass_test blasius_bypass_stress blasius_consumer_scan_tests bench_consumer_scan \
    blasius_cxx_test_wrapper_runtime blasius_dropin_test
aarch64-linux-gnu-readelf -h /build/tests/bypass/blasius_bypass_test | grep Machine
ctest --test-dir /build -j8 -L bypass --output-on-failure

# Scan cost: 200 copies of the override Consumer, one preloaded fake provider.
mkdir -p /tmp/cons
for i in $(seq 1 200); do cp /build/tests/bypass/libbypass_cons_override.so /tmp/cons/libcons_$i.so; done
echo "== bench_consumer_scan, 200 override Consumers, LD_PRELOAD fake provider (qemu: slower than hardware)"
LD_PRELOAD=/build/tests/bypass/libbypass_fakeprov.so "${emu[@]}" /build/src/mgr/bench_consumer_scan /tmp/cons/*.so
