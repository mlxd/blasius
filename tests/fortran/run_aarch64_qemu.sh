#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
#
# The Fortran entry points on aarch64: cross-builds libblasius and the tests and
# runs them under qemu-aarch64-static. Run from anywhere, on an x86_64 host with
# docker, with a Reference-LAPACK source tree (the one CMake fetched will do):
#
#   tests/fortran/run_aarch64_qemu.sh build/default/_deps/blasius_ref_lapack-src [archive|dropin]...
#
# Same container recipe as tests/isolation/run_aarch64_qemu.sh, plus gfortran.
#   1. ctest -L fortran_names: arguments, hidden lengths, results, Gaps and Swaps through
#      the entry points (src/mgr/test_fortran_names.cpp, test_fortran_lengths.cpp).
#   2. BLAS/TESTING and the LAPACK programs of TESTING in double precision, real
#      and complex, both widths: through libblasius_fortran.a and libblasius to a
#      shared library of the reference BLAS and LAPACK, against the same programs
#      linked to that library directly (check_blas_testing.py,
#      check_lapack_testing.py). The aarch64 Shipped baseline takes too long to
#      build here, and what is under test is the way there. The library has no
#      CBLAS, so the COMPLEX dot products go through the CBLAS Adapter.
#      `archive` (the default) links the programs with libblasius_fortran.a, `dropin` with the
#      drop-in libblas.so.3 and liblapack.so.3.
# The emulated programs take about JOBS (3) processors for up to an hour each way.
# On real aarch64 hardware use the ordinary build and `ctest -L fortran_names`.
set -euo pipefail

if [[ "${1:-}" != "--inside" ]]; then
    [[ $# -ge 1 && -d "$1/TESTING/LIN" ]] || { echo "usage: $0 <Reference-LAPACK source tree> [archive|dropin]..." >&2; exit 2; }
    src=$(cd "$(dirname "$0")/../.." && pwd)
    lapack=$(cd "$1" && pwd); shift
    qemu=${QEMU_AARCH64:-/usr/bin/qemu-aarch64-static}
    exec docker run --rm --ulimit core=0 --network host --cpuset-cpus=0-7 --memory=6g --memory-swap=8g -e JOBS="${JOBS:-3}" \
        -v "$src":/src:ro -v "$lapack":/lapack:ro -v "$qemu":/qemu/qemu-aarch64-static:ro \
        debian:trixie-slim bash /src/tests/fortran/run_aarch64_qemu.sh --inside "$@"
fi
shift
[[ $# -gt 0 ]] || set -- archive

ulimit -c 0 # qemu writes a large core per crash
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null
apt-get install -y -qq --no-install-recommends gcc-aarch64-linux-gnu g++-aarch64-linux-gnu \
    gfortran-aarch64-linux-gnu cmake ninja-build git ca-certificates python3-pytest >/dev/null

run=(/qemu/qemu-aarch64-static -L /usr/aarch64-linux-gnu)
cmake -S /src -B /build -G Ninja -DBLASIUS_TESTS=ON -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
    -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++ \
    "-DCMAKE_CROSSCOMPILING_EMULATOR=$(IFS=';'; echo "${run[*]}")" \
    -DBLASIUS_LAPACK_SRC=/lapack -DBLASIUS_BASELINE_LINK=none -DBLASIUS_TEST_MKL_RT= >/dev/null
cmake --build /build -j"$JOBS" --target blasius blasius_fortran blasius_fortran64 blasius_dropin blasius_fortran_names_tests
aarch64-linux-gnu-readelf -h /build/libblasius.so | grep Machine
echo "exported Fortran names: $(aarch64-linux-gnu-nm -D --defined-only /build/libblasius.so | grep -c '_$')"
ctest --test-dir /build -L fortran_names --output-on-failure

cross=aarch64-linux-gnu
# The reference library's sources: the two modules first, then the routines of the table.
python3 -B - > /tmp/sources <<'PY'
import sys
from pathlib import Path
sys.path.insert(0, "/src/tools")
import gen_fortran_names as gen
ref = Path("/lapack")
blas = gen.sources(ref / "BLAS/SRC")
skip = gen.xblas_files(ref) | gen.MODULES | {p.name for p in blas}
routines = [p for p in gen.sources(ref / "SRC") if p.name not in skip]
print(*blas, *routines, *(ref / "INSTALL" / f for f in gen.INSTALL.values()), sep="\n")
PY
# Its XERBLA prints and returns, as OpenBLAS's and MKL's do. The reference one stops the program,
# and the error exits of TESTING/?ec.in cannot be switched off.
cat > /tmp/xerbla.f90 <<'F'
subroutine xerbla(srname, info)
    character(*) :: srname
    integer :: info
    print *, '** On entry to ', srname, ' parameter', info, ' had an illegal value'
end
F
check() { # check <script> <width> <name> <options>...: one of tests/fortran's checks for one width
    local script=$1 width=$2 name=$3 int=''; shift 3
    [[ $width == ilp64 ]] && int=64
    # The file comes first: pytest finds the options in the conftest.py beside it.
    python3 -I -B -m pytest -q -s "/src/tests/fortran/$script" \
        --fc $cross-gfortran --cc $cross-gcc --ar $cross-ar --objcopy $cross-objcopy --nm $cross-nm \
        --emulator "${run[*]}" --width "$width" --provider reference --provider-lib "/t/libref_$width.so" \
        --blasius /build/libblasius.so --fortran-names "/build/src/compat/libblasius_fortran$int.a" \
        --ref-lapack /lapack --programs "/t/programs_$width" --work "/t/$name-$width" "$@"
}
mkdir /t
for width in lp64 ilp64; do
    int=(); [[ $width == ilp64 ]] && int=(-fdefault-integer-8)
    mkdir "/t/$width"
    for module in la_constants.f90 la_xisnan.F90; do
        (cd "/t/$width" && $cross-gfortran -O1 -w -fPIC "${int[@]}" -c "/lapack/SRC/$module")
    done
    (cd "/t/$width" && xargs -n 40 -P "$JOBS" $cross-gfortran -O1 -w -fPIC "${int[@]}" -c < /tmp/sources)
    (cd "/t/$width" && $cross-gfortran -O1 -w -fPIC "${int[@]}" -c /tmp/xerbla.f90)
    $cross-gfortran -shared "/t/$width"/*.o -o "/t/libref_$width.so"
    check check_lapack_testing.py $width build -k build --jobs "$JOBS"
done
real=xlintstd,xlintstrfd,xlintstds,xeigtstd
complex=xlintstz,xlintstrfz,xlintstzc,xeigtstz
status=0
for way in "$@"; do
    link=(); [[ $way == dropin ]] && link=(--dropin /build/dropin)
    for width in lp64 ilp64; do
        log=/t/$way-$width
        check check_blas_testing.py $width "$way-blas" "${link[@]}" > "$log-blas.log" 2>&1 & blas=$!
        check check_lapack_testing.py $width "$way-real" "${link[@]}" -k same --drivers $real > "$log-real.log" 2>&1 & first=$!
        check check_lapack_testing.py $width "$way-complex" "${link[@]}" -k same --drivers $complex > "$log-complex.log" 2>&1 & second=$!
        wait $blas || status=1
        wait $first || status=1
        wait $second || status=1
        echo "== $way, $width"
        cat "$log"-{blas,real,complex}.log
    done
done
exit $status
