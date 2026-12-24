#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
#
# blasius.dropin on aarch64: cross-builds libblasius, the drop-in libraries and the Python
# extension, and runs the drop-in tests under qemu-aarch64-static with an emulated CPython and the
# aarch64 NumPy and SciPy wheels from PyPI. Run from anywhere, on an x86_64 host with docker:
#
#   tests/dropin/run_aarch64_qemu.sh <lib/blasius directory of an aarch64 Shipped baseline> [suite]...
#
# The baseline comes from tools/ci/lapack_aarch64_flang.sh or tools/ci/baseline_aarch64.sh. The
# suites are the dropin.suite.* tests by name (direct, baseline, bundled); without any, only the
# quick tests run. `direct` has to come first, since the others are compared with it. Each suite
# takes an hour or more.
#
#   1. ctest -L dropin: exports, calls, Swap and Bypass through the libraries, the ones with a
#      distribution's names included. For the reference BLAS and LAPACK programs through those:
#      tests/fortran/run_aarch64_qemu.sh <Reference-LAPACK> dropin.
#   2. The cases of tests/python/dropin_check.py and run_check.py, then the suites, through wheel_check.py. Debian's
#      arm64 CPython is unpacked, not installed, and `blasius` is laid out as in the wheel.
#
# On real aarch64 hardware use the ordinary build and `ctest -L dropin`.
set -euo pipefail

if [[ "${1:-}" != "--inside" ]]; then
    [[ $# -ge 1 && -f "$1/libblasius_openblas_ilp64.so" ]] || { sed -n '7,17s/^# \{0,1\}//p' "$0" >&2; exit 2; }
    baseline=$(cd "$1" && pwd); shift
    src=$(cd "$(dirname "$0")/../.." && pwd)
    qemu=${QEMU_AARCH64:-/usr/bin/qemu-aarch64-static}
    exec docker run --rm --ulimit core=0 --network host --cpuset-cpus=0-7 --memory=6g --memory-swap=8g -e JOBS="${JOBS:-3}" \
        -v "$src":/src:ro -v "$baseline":/baseline:ro -v "$qemu":/qemu/qemu-aarch64-static:ro \
        debian:trixie-slim bash /src/tests/dropin/run_aarch64_qemu.sh --inside "$@"
fi
shift

ulimit -c 0 # qemu writes a large core per crash
export DEBIAN_FRONTEND=noninteractive
dpkg --add-architecture arm64
apt-get update -qq >/dev/null
apt-get install -y -qq --no-install-recommends binutils gcc-aarch64-linux-gnu g++-aarch64-linux-gnu cmake ninja-build git \
    ca-certificates curl python3-dev python3-pip python3-pytest >/dev/null

# Debian's arm64 CPython and what it needs, unpacked into a root of its own.
mkdir -p /debs/partial /arm
apt-get install -y -qq --no-install-recommends --download-only -o Dir::Cache::archives=/debs \
    python3.13:arm64 libpython3.13-dev:arm64 libstdc++6:arm64 libgfortran5:arm64 >/dev/null
for deb in /debs/*_arm64.deb; do dpkg -x "$deb" /arm; done
[[ -e /arm/lib ]] || ln -s usr/lib /arm/lib
site=/arm/usr/lib/python3/dist-packages
mkdir -p "$site"
# How the emulated interpreter starts itself again (multiprocessing, subprocess): the kernel runs
# this script, and could not run an aarch64 executable.
cat > /usr/local/bin/python-aarch64 <<'SH'
#!/bin/sh
exec /qemu/qemu-aarch64-static -L /arm /arm/usr/bin/python3.13 "$@"
SH
chmod +x /usr/local/bin/python-aarch64
echo 'import sys; sys.executable = "/usr/local/bin/python-aarch64"' > "$site/emulated.pth"

python3 -m pip install --quiet --break-system-packages --root-user-action=ignore nanobind
common=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64
    -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++
    -DBLASIUS_FORTRAN_ADAPTERS=OFF -DBLASIUS_EXAMPLES=OFF)

echo "== the libraries"
cmake -S /src -B /build "${common[@]}" -DBLASIUS_TESTS=ON -DBLASIUS_BASELINE_LINK=none -DBLASIUS_TEST_MKL_RT= -DBLASIUS_PYTEST_PYTHON=/usr/bin/python3 \
    "-DCMAKE_CROSSCOMPILING_EMULATOR=/qemu/qemu-aarch64-static;-L;/usr/aarch64-linux-gnu" >/dev/null
cmake --build /build -j"$JOBS" --target blasius_dropin_test blasius_dropin_scan dropin_module_plain blasius_scipy_lp64 blasius_scipy_ilp64 \
    blasius_dropin_system_test blasius_dropin dropin_program dropin_no_name >/dev/null
aarch64-linux-gnu-readelf -h /build/src/compat/libblasius_scipy_lp64.so | grep Machine
ctest --test-dir /build -L dropin -LE 'python|slow' --output-on-failure

echo "== the Python package"
cmake -S /src -B /package "${common[@]}" -DBLASIUS_TESTS=OFF -DBLASIUS_BASELINE_DIR=/baseline -DBLASIUS_PYTHON=ON \
    -DBLASIUS_WHEEL_LAYOUT=ON -DBLASIUS_COMMAND=OFF -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_INSTALL_PREFIX="$site/blasius" \
    -DPython_EXECUTABLE=/usr/bin/python3 -DPython_INCLUDE_DIR=/arm/usr/include/python3.13 \
    -DCMAKE_CXX_FLAGS=-I/arm/usr/include >/dev/null
cmake --build /package -j"$JOBS" --target blasius blasius_override blasius_scipy_lp64 blasius_scipy_ilp64 blasius_dropin _blasius >/dev/null
cmake --install /package --component BLASius_Runtime >/dev/null
cp /src/python/blasius/*.py "$site/blasius/"

# What python.wheel_build and python.dropin_install leave behind.
work=/work
mkdir -p "$work/dropin"
pip_arm=(python3 -m pip install --quiet --root-user-action=ignore --only-binary :all: --python-version 3.13
    --implementation cp --platform manylinux_2_28_aarch64 --platform manylinux_2_27_aarch64
    --platform manylinux2014_aarch64 --platform manylinux_2_17_aarch64)
"${pip_arm[@]}" --no-deps --target "$work/dropin/packages" -r /src/tests/python/dropin_requirements.txt
"${pip_arm[@]}" --target "$site" "$(grep '^pytest==' /src/tools/ci/requirements-dev.txt)"
echo "{\"python\": \"/usr/local/bin/python-aarch64\", \"site\": \"$site\", \"version\": \"\"}" > "$work/abi3.json"

# qemu has no real processor behind it: pin OpenBLAS's choice of kernels.
export OPENBLAS_CORETYPE=NEOVERSEN1
check() { # check <node of wheel_check.py>: one test, as tests/python/CMakeLists.txt runs it
    python3 -I -B -m pytest -q -s "/src/tests/python/wheel_check.py::$1" --work "$work" \
        --fixture "fortran_1=/build/src/mgr/libtest_fortran_names_provider_1.so" \
        --fixture "fortran_2=/build/src/mgr/libtest_fortran_names_provider_2.so" \
        --fixture "plain_module=/build/tests/dropin/libdropin_module_plain.so"
}
status=0
for case in dropin:{alone,late_numpy,late_scipy,absent,results,bindings,swap,bundled,threads,pools,report,report_plain} \
    run:{same,served,pools,warning,usage}; do
    echo "== $case"
    check "test_${case%:*}[${case#*:}]" > /tmp/log 2>&1 && tail -1 /tmp/log || { cat /tmp/log; status=1; }
done
for suite in "$@"; do
    node="test_dropin_suite[$suite]"
    [[ $suite == direct ]] && node=test_dropin_suite_direct
    echo "== suite $suite"
    check "$node" || status=1
done
exit $status
