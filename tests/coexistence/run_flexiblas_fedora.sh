#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
#
# The coexistence tests with FlexiBLAS as Fedora installs it, 32-bit and 64-bit
# integers. Builds libblasius and the tests in a throwaway container and runs
# `ctest -L coexistence` there. Run from anywhere, on a host with docker:
#
#   tests/coexistence/run_flexiblas_fedora.sh
#
# BLASius is built with no Shipped baseline, which would take too long here, so
# the step before the first Swap is left out. The host's libblastrampoline tests
# run it.
#
# FlexiBLAS is LGPL. The container installs the distribution's binary packages,
# without the -devel ones; the tests open them by name and nothing is copied out.
# A missing FlexiBLAS is a failure here, not a skip. libblastrampoline is not
# packaged for Fedora 43, so its tests skip: run those on a host that has it.
set -euo pipefail

if [[ "${1:-}" != "--inside" ]]; then
    src=$(cd "$(dirname "$0")/../.." && pwd)
    exec docker run --rm --ulimit core=0 --network host --cpuset-cpus=0-7 -e JOBS="${JOBS:-3}" \
        -v "$src":/src:ro "${FEDORA_IMAGE:-fedora:43}" bash /src/tests/coexistence/run_flexiblas_fedora.sh --inside
fi

ulimit -c 0
dnf -q -y install python3 gcc gcc-c++ cmake ninja-build git-core \
    flexiblas-netlib flexiblas-netlib64 flexiblas-openblas-serial flexiblas-openblas-serial64 \
    openblas-serial openblas-serial64 openblas-serial64_ >/dev/null 2>&1
rpm -q flexiblas openblas gcc

cmake -S /src -B /build -G Ninja -DBLASIUS_TESTS=ON -DCMAKE_BUILD_TYPE=Release \
    -DBLASIUS_FORTRAN_ADAPTERS=OFF -DBLASIUS_BASELINE_LINK=none >/dev/null
cmake --build /build -j"$JOBS" --target blasius_coexistence_test | tail -1
status=0
for peer in flexiblas flexiblas64; do
    BLASIUS_EXPECT_PROVIDER=$peer ctest --test-dir /build -R "^coexistence\.$peer\." --output-on-failure || status=1
done
ctest --test-dir /build -R '^coexistence\.lbt\.' --output-on-failure || status=1
exit $status
