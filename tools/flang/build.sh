#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Opt-in build of an LLVM Flang toolchain into a prefix. BLASius uses Flang
# and never builds it by default (ADR 0011). Nothing in CMake runs this script:
# you run it, then point BLASius at the result with
# -DCMAKE_Fortran_COMPILER=<prefix>/bin/flang. Flang wheels on PyPI will replace
# it.
#
# What it builds, from the pinned llvm-project release tarball (Apache-2.0 WITH
# LLVM-exception): clang, MLIR and Flang, plus the flang-rt runtime as a PIC
# static libflang_rt.runtime.a. On aarch64 it adds the compiler-rt builtins.
# FLANG_RUNTIME_F128_MATH_LIB stays empty, so the runtime never needs
# libquadmath, and the script fails if anything it installed does. The
# compiler's own constant folder (flang/lib/Evaluate) would otherwise detect
# the host libquadmath and link it, so that detection is switched off
# (FOUND_QUADMATH_LIB=FALSE): a first build without this made flang, tco, bbc
# and fir-opt need libquadmath.so.0.
#
# The driver does not default to -pie (CLANG_DEFAULT_PIE_ON_LINUX=OFF): the
# manylinux_2_28 gcc-toolset compiles non-PIE objects by default, and a -pie
# link of those fails ("R_X86_64_32 ... can not be used when making a PIE
# object"), as the LAPACK gate's mixed C and Fortran drivers found. A non-PIE
# link accepts both kinds of object.
#
# It runs in the stock manylinux_2_28 image (gcc-toolset) as well as on a plain
# Linux host. The compiler is linked against a static libstdc++ and none of
# zlib, zstd, libxml2, terminfo or libedit, so the prefix needs only glibc, and
# only as new as the host that built it: build in manylinux_2_28 for 2.28. On
# aarch64 it builds natively and is never emulated.
#
# Usage:
#   tools/flang/build.sh --prefix DIR --jobs N [options]
#   tools/flang/build.sh --check-only --prefix DIR [--baseline-dir DIR]
#
#   --prefix DIR        install prefix (required)
#   --jobs N            compile jobs (required; the physical core count, never nproc)
#   --link-jobs N       LLVM_PARALLEL_LINK_JOBS (default 2: a flang link is memory heavy)
#   --compile-jobs N    LLVM_PARALLEL_COMPILE_JOBS (default: --jobs; lower it on OOM)
#   --cpus LIST         run the build under `taskset -c LIST` (e.g. 0-7)
#   --workdir DIR       source, downloads and build tree (default ~/.cache/blasius/flang)
#   --clean             delete the build tree and the extracted source on success
#   --baseline-dir DIR  also check a baseline built with this Flang (lib/blasius dir)
#   --max-glibc V       highest GLIBC_ version allowed (default 2.28)
#   --check-only        only run the checks on an existing prefix
#
# Environment: LLVM_VERSION (default 23.1.6, the release ext/baseline/llvm.pin pins),
# LLVM_SHA256 (required for any other version), PYTHON3 (a Python >= 3.8; the
# manylinux system python is too old, use /opt/python/cp312-cp312/bin/python3).
# Needs cmake, ninja, curl, tar with xz, binutils and a C++17 compiler.
set -euo pipefail

LLVM_VERSION=${LLVM_VERSION:-23.1.6}
# SHA-256 of llvm-project-<version>.src.tar.xz, from the llvmorg-<version>
# release; checked against the digest GitHub shows for the asset.
declare -A PIN=(
    [23.1.6]=d3b86ab29cfb4445a6652e5c2642ccc75e04e38084dde3701d323320f35a31da
)
SHA256=${LLVM_SHA256:-${PIN[$LLVM_VERSION]:-}}

PREFIX= JOBS= LINK_JOBS=2 COMPILE_JOBS= CPUS= CLEAN=0 CHECK_ONLY=0 BASELINE_DIR= MAX_GLIBC=2.28
WORK=${XDG_CACHE_HOME:-$HOME/.cache}/blasius/flang

die() { echo "build.sh: error: $*" >&2; exit 1; }
log() { echo "[flang] $*" >&2; }

while [ $# -gt 0 ]; do
    case $1 in
        --prefix) PREFIX=$2; shift 2 ;;
        --jobs) JOBS=$2; shift 2 ;;
        --link-jobs) LINK_JOBS=$2; shift 2 ;;
        --compile-jobs) COMPILE_JOBS=$2; shift 2 ;;
        --cpus) CPUS=$2; shift 2 ;;
        --workdir) WORK=$2; shift 2 ;;
        --clean) CLEAN=1; shift ;;
        --baseline-dir) BASELINE_DIR=$2; shift 2 ;;
        --max-glibc) MAX_GLIBC=$2; shift 2 ;;
        --check-only) CHECK_ONLY=1; shift ;;
        -h|--help) sed -n '2,/^set -euo/p' "$0" | sed '$d;s/^# \{0,1\}//'; exit 0 ;;
        *) die "unknown argument $1" ;;
    esac
done
[ -n "$PREFIX" ] || die "--prefix is required"
if [ "$CHECK_ONLY" = 0 ]; then
    [ -n "$JOBS" ] || die "--jobs is required (the physical core count; this script never uses nproc)"
    [ -n "$SHA256" ] || die "no pinned SHA-256 for LLVM $LLVM_VERSION: set LLVM_SHA256"
    COMPILE_JOBS=${COMPILE_JOBS:-$JOBS}
fi

ARCH=$(uname -m)
TARBALL=llvm-project-$LLVM_VERSION.src.tar.xz
URL=https://github.com/llvm/llvm-project/releases/download/llvmorg-$LLVM_VERSION/$TARBALL

# --- Checks ------------------------------------------------------------------

# Highest GLIBC_x.y version an ELF file's dynamic symbols reference ("" if none).
max_glibc() {
    { readelf --dyn-syms -W "$1" 2>/dev/null | grep -o 'GLIBC_[0-9][0-9.]*' || true; } \
        | sed 's/GLIBC_//' | sort -V | tail -1
}

# True when version $1 is at most $2.
ver_le() { [ "$(printf '%s\n%s\n' "$1" "$2" | sort -V | tail -1)" = "$2" ]; }

is_elf() { [ "$(head -c4 "$1" 2>/dev/null | od -An -c | tr -d ' ')" = '177ELF' ]; }

run_checks() {
    local fail=0 f v rt
    log "checks on $PREFIX (glibc ceiling $MAX_GLIBC)"
    [ -x "$PREFIX/bin/flang" ] || die "$PREFIX/bin/flang is missing"
    rt=$(find "$PREFIX" -name libflang_rt.runtime.a | head -1)
    [ -n "$rt" ] || die "libflang_rt.runtime.a is not in $PREFIX"

    # 1. No libquadmath: no such file, no NEEDED entry in any ELF file of the
    #    prefix, and no quadmath symbol referenced by the runtime archives.
    echo "--- check 1: no libquadmath anywhere in the prefix's runtime"
    if find "$PREFIX" -name '*quadmath*' | grep .; then
        echo "FAIL: a quadmath file is in the prefix"; fail=1
    fi
    while IFS= read -r f; do
        is_elf "$f" || continue
        if readelf -d -W "$f" 2>/dev/null | grep -q 'NEEDED.*quadmath'; then
            echo "FAIL: $f needs libquadmath"; fail=1
        fi
    done < <(find "$PREFIX" -type f \( -perm -u+x -o -name '*.so*' \))
    while IFS= read -r f; do
        if nm -A "$f" 2>/dev/null | grep -qiE ' U .*(quadmath|[a-z0-9]q$)'; then
            nm -A "$f" | grep -iE ' U .*(quadmath|[a-z0-9]q$)' | head -5
            echo "FAIL: $f references libquadmath symbols"; fail=1
        fi
    done < <(find "$PREFIX" -name 'libflang_rt*.a')
    [ "$fail" = 0 ] && echo "ok: no libquadmath file, NEEDED entry or symbol"

    # 2. The runtime is PIC: no absolute (non-PIC) relocations in code, and a
    #    shared library links against it and runs.
    echo "--- check 2: $rt is PIC"
    case $ARCH in
        x86_64) bad='R_X86_64_32S?[[:space:]]' ;;
        aarch64) bad='R_AARCH64_(ABS32|MOVW_UABS)' ;;
        *) bad='^$' ;;
    esac
    if readelf -r -W "$rt" 2>/dev/null | awk '/^Relocation section/ {skip = ($0 ~ /debug/)} !skip' \
            | grep -E "$bad" | head -5 | grep .; then
        echo "FAIL: non-PIC relocations in $rt"; fail=1
    else
        echo "ok: no absolute relocations ($bad) in code sections"
    fi
    local t
    t=$(mktemp -d)
    printf 'subroutine hello()\n  print *, "flang-rt PIC ok", 2.0**10\nend subroutine\n' > "$t/s.f90"
    printf 'program p\n  call hello()\nend program\n' > "$t/m.f90"
    if "$PREFIX/bin/flang" -fPIC -shared "$t/s.f90" -o "$t/libs.so" 2> "$t/err" \
        && "$PREFIX/bin/flang" "$t/m.f90" -L"$t" -ls -Wl,-rpath,"$t" -o "$t/m" 2>> "$t/err" \
        && "$t/m" | grep -q 'PIC ok'; then
        echo "ok: a shared library linked with the static runtime runs"
        readelf -d -W "$t/libs.so" | grep NEEDED | sed 's/^/    /'
    else
        cat "$t/err"; echo "FAIL: shared-library link or run"; fail=1
    fi
    rm -rf "$t"

    # 3. glibc floor: the compiler, its tools and any baseline built with it.
    echo "--- check 3: GLIBC_ symbol versions <= $MAX_GLIBC"
    local worst=0.0
    local -a targets=()
    while IFS= read -r f; do targets+=("$f"); done < <(find "$PREFIX/bin" -type f -perm -u+x)
    if [ -n "$BASELINE_DIR" ]; then
        [ -d "$BASELINE_DIR" ] || die "--baseline-dir $BASELINE_DIR is not a directory"
        while IFS= read -r f; do targets+=("$f"); done \
            < <(find "$BASELINE_DIR" -type f \( -name '*.so*' -o -name '*.a' -o -name '*.o' \))
    fi
    for f in "${targets[@]}"; do
        is_elf "$f" || continue
        v=$(max_glibc "$f")
        [ -n "$v" ] || continue
        ver_le "$v" "$worst" || worst=$v
        ver_le "$v" "$MAX_GLIBC" || { echo "FAIL: $f needs GLIBC_$v"; fail=1; }
    done
    echo "highest GLIBC_ version over ${#targets[@]} files: $worst"
    if [ -n "$BASELINE_DIR" ]; then
        while IFS= read -r f; do
            is_elf "$f" || continue
            echo "baseline $f: max GLIBC_$(max_glibc "$f"); NEEDED:" \
                "$({ readelf -d -W "$f" | grep -o 'NEEDED.*\[[^]]*\]' | grep -o '\[.*\]' | tr -d '[]' || true; } | tr '\n' ' ')"
        done < <(find "$BASELINE_DIR" -type f -name '*.so*')
    else
        echo "(no --baseline-dir: only the toolchain's own binaries were checked)"
    fi
    [ "$fail" = 0 ] || die "checks failed"
    log "checks passed"
}

if [ "$CHECK_ONLY" = 1 ]; then run_checks; exit 0; fi

# --- Build -------------------------------------------------------------------

for t in cmake ninja curl tar sha256sum readelf nm; do
    command -v "$t" >/dev/null || die "$t not found (ninja: pip install ninja)"
done
PYTHON3=${PYTHON3:-$(command -v python3 || true)}
[ -n "$PYTHON3" ] || die "no python3 (set PYTHON3)"
"$PYTHON3" -c 'import sys; sys.exit(sys.version_info < (3, 8))' \
    || die "$PYTHON3 is older than 3.8 (set PYTHON3; manylinux: /opt/python/cp312-cp312/bin/python3)"

mkdir -p "$WORK/dl" "$WORK/src" "$PREFIX"
PREFIX=$(cd "$PREFIX" && pwd)
WORK=$(cd "$WORK" && pwd)
SRC=$WORK/src/llvm-project-$LLVM_VERSION.src
BUILD=$WORK/build
LAUNCH=()
[ -z "$CPUS" ] || LAUNCH=(taskset -c "$CPUS")

T0=$(date +%s)
if [ ! -f "$WORK/dl/$TARBALL" ]; then
    log "fetching $URL"
    curl -fL --retry 3 -o "$WORK/dl/$TARBALL.part" "$URL"
    mv "$WORK/dl/$TARBALL.part" "$WORK/dl/$TARBALL"
fi
echo "$SHA256  $WORK/dl/$TARBALL" | sha256sum -c - || die "SHA-256 mismatch for $TARBALL"
if [ ! -d "$SRC" ]; then
    log "extracting"
    tar -xJf "$WORK/dl/$TARBALL" -C "$WORK/src"
fi

RUNTIMES=flang-rt
EXTRA=()
if [ "$ARCH" = aarch64 ]; then
    # compiler-rt builtins, as the aarch64 recipe in
    # tools/ci/aarch64_llvm_setup.sh needs them. Written
    # for real arm64 hardware; not yet run.
    RUNTIMES="flang-rt;compiler-rt"
    EXTRA+=(-DCOMPILER_RT_BUILD_BUILTINS=ON -DCOMPILER_RT_BUILD_SANITIZERS=OFF
            -DCOMPILER_RT_BUILD_XRAY=OFF -DCOMPILER_RT_BUILD_LIBFUZZER=OFF
            -DCOMPILER_RT_BUILD_PROFILE=OFF -DCOMPILER_RT_BUILD_MEMPROF=OFF
            -DCOMPILER_RT_BUILD_ORC=OFF -DCOMPILER_RT_BUILD_CTX_PROFILE=OFF)
fi

log "configuring: LLVM $LLVM_VERSION, $ARCH, compile jobs $COMPILE_JOBS, link jobs $LINK_JOBS"
"${LAUNCH[@]}" cmake -G Ninja -S "$SRC/llvm" -B "$BUILD" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" \
    -DPython3_EXECUTABLE="$PYTHON3" \
    -DLLVM_ENABLE_PROJECTS="clang;mlir;flang" \
    -DLLVM_ENABLE_RUNTIMES="$RUNTIMES" \
    -DLLVM_TARGETS_TO_BUILD=host \
    -DLLVM_INSTALL_TOOLCHAIN_ONLY=ON \
    -DLLVM_PARALLEL_COMPILE_JOBS="$COMPILE_JOBS" \
    -DLLVM_PARALLEL_LINK_JOBS="$LINK_JOBS" \
    -DLLVM_STATIC_LINK_CXX_STDLIB=ON \
    -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF \
    -DLLVM_ENABLE_TERMINFO=OFF -DLLVM_ENABLE_LIBEDIT=OFF \
    -DLLVM_ENABLE_ASSERTIONS=OFF \
    -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF \
    -DLLVM_INCLUDE_DOCS=OFF -DCLANG_INCLUDE_TESTS=OFF -DMLIR_INCLUDE_TESTS=OFF \
    -DFLANG_INCLUDE_TESTS=OFF -DFLANG_RT_INCLUDE_TESTS=OFF \
    -DFLANG_RUNTIME_F128_MATH_LIB="" \
    -DFOUND_QUADMATH_LIB=FALSE \
    -DCLANG_DEFAULT_PIE_ON_LINUX=OFF \
    "${EXTRA[@]}"

# Peak disk: sample the source, build tree and prefix while ninja runs.
MEASURE=$WORK/disk-samples.txt
: > "$MEASURE"
( while sleep 60; do du -sk "$BUILD" "$PREFIX" "$WORK/src" 2>/dev/null | awk '{s+=$1} END {print s}' >> "$MEASURE"; done ) &
SAMPLER=$!
trap 'kill $SAMPLER 2>/dev/null || true' EXIT

log "building (this takes hours; see docs/DEVELOPMENT.md, Building a Flang toolchain)"
"${LAUNCH[@]}" ninja -C "$BUILD" -j "$JOBS" install
kill $SAMPLER 2>/dev/null || true
T1=$(date +%s)
PEAK_KB=$(sort -n "$MEASURE" | tail -1)
log "build and install: $(( (T1 - T0) / 60 )) min wall; peak sampled disk (src+build+prefix): $(( ${PEAK_KB:-0} / 1048576 )) GiB"
log "prefix size: $(du -sh "$PREFIX" | cut -f1)"

run_checks

if [ "$CLEAN" = 1 ]; then
    log "removing build tree and source"
    rm -rf "$BUILD" "$SRC"
fi
echo "Use it with: -DCMAKE_Fortran_COMPILER=$PREFIX/bin/flang"
