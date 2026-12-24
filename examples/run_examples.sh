#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Build every example and run each one under a different BLAS provider path.
#
#   ./run_examples.sh              build + run everything
#   ./run_examples.sh --build      build only
#   ./run_examples.sh --venv       (re)create the Python venv only
#   ./run_examples.sh --bench      build + run the benchmark matrix only
#
# Layout produced (all gitignored):
#   examples/.venv          python3.14 venv with numpy + scipy (wheel-bundled BLAS)
#   examples/build          internal build (add_subdirectory consumption)
#   examples/install        install prefix used by the external example
#   examples/build-external external build (find_package consumption)

set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(dirname "$here")"

PYTHON_BIN="${PYTHON_BIN:-/usr/bin/python3.14}"
venv="$here/.venv"
build="$here/build"
prefix="$here/install"
build_external="$here/build-external"

bold() { printf '\n\033[1m== %s\033[0m\n' "$*"; }
step() { printf '\n\033[36m-- %s\033[0m\n' "$*"; }

# ---------------------------------------------------------------- python venv
setup_venv() {
    if [[ ! -x "$venv/bin/python" ]]; then
        bold "creating venv ($PYTHON_BIN)"
        "$PYTHON_BIN" -m venv "$venv"
        "$venv/bin/pip" install --quiet --upgrade pip
        "$venv/bin/pip" install --quiet numpy scipy
        # oneMKL is optional: the wheel is large and not available everywhere.
        "$venv/bin/pip" install --quiet mkl || echo "note: 'pip install mkl' failed; MKL paths will be skipped" >&2
    fi
    "$venv/bin/python" "$here/python/blas_paths.py"
}

# Providers discovered by dlsym-probing the installed libraries. Each is
# hoisted into <PREFIX>_BLASIUS_* shell variables so the paths below can point
# any example at any of them.
#
#   SCIPY_*  scipy wheel   : OpenBLAS LP64,  scipy_ prefix
#   NUMPY_*  numpy wheel   : OpenBLAS ILP64, scipy_ prefix + 64_ suffix
#   MKL_*    pip/system MKL: oneMKL LP64,    unmangled
#   MKL64_*  the same library's ILP64 entry points (_64 suffix)
load_providers() {
    local script="$here/python/blas_paths.py"
    hoist() { # hoist <var-prefix> <provider> [width]
        local block
        block="$("$venv/bin/python" "$script" --env "$2" ${3:+--width "$3"} 2>/dev/null)" || return 1
        [[ -z "$block" ]] && return 1
        eval "$(printf '%s\n' "$block" | sed "s/^/$1_/")"
    }

    hoist SCIPY scipy lp64 || echo "warning: no scipy wheel BLAS found" >&2
    hoist NUMPY numpy ilp64 || echo "warning: no numpy wheel BLAS found" >&2
    # oneMKL: the pip wheel first, then a system install.
    hoist MKL mkl lp64 || hoist MKL mkl-system lp64 || MKL_BLASIUS_BLAS_LIB=""
    hoist MKL64 mkl ilp64 || hoist MKL64 mkl-system ilp64 || MKL64_BLASIUS_BLAS_LIB=""
}

# ---------------------------------------------------------------------- builds
build_all() {
    bold "internal build (add_subdirectory)"
    cmake -B "$build" -S "$root" -DBLASIUS_EXAMPLES=ON -DCMAKE_BUILD_TYPE=Release >/dev/null
    cmake --build "$build" -j"$(nproc)" >/dev/null
    echo "built: $build/examples/internal"

    bold "external build (install + find_package)"
    cmake --install "$build" --prefix "$prefix" >/dev/null
    cmake -B "$build_external" -S "$here/external" -DCMAKE_PREFIX_PATH="$prefix" >/dev/null
    cmake --build "$build_external" -j"$(nproc)" >/dev/null
    echo "built: $build_external"
}

# ------------------------------------------------------------------- run paths
run_all() {
    local bin="$build/examples/internal"

    bold "path 1 — the Default search (no configuration at all)"
    echo "With nothing configured, both widths get the Shipped baseline;"
    echo "BLASIUS_LOG=info shows it."
    step "example_dense_dispatch (both widths)"
    env -u BLASIUS_BLAS_LIB -u BLASIUS_BLAS_PREFIX -u BLASIUS_BLAS_SUFFIX \
        BLASIUS_LOG=info "$bin/example_dense_dispatch"

    bold "path 2 — environment: scipy's wheel-bundled OpenBLAS (LP64)"
    echo "lib: $SCIPY_BLASIUS_BLAS_LIB"
    echo "symbols: ${SCIPY_BLASIUS_BLAS_PREFIX}cblas_dgemm${SCIPY_BLASIUS_BLAS_SUFFIX}"
    step "example_dense_dispatch --lp64"
    BLASIUS_LOG=info \
        BLASIUS_BLAS_LIB="$SCIPY_BLASIUS_BLAS_LIB" \
        BLASIUS_BLAS_PREFIX="$SCIPY_BLASIUS_BLAS_PREFIX" \
        BLASIUS_BLAS_SUFFIX="$SCIPY_BLASIUS_BLAS_SUFFIX" \
        BLASIUS_INDEX_WIDTH=lp64 \
        "$bin/example_dense_dispatch" --lp64

    bold "path 3 — environment: numpy's wheel-bundled OpenBLAS (ILP64)"
    echo "lib: $NUMPY_BLASIUS_BLAS_LIB"
    echo "symbols: ${NUMPY_BLASIUS_BLAS_PREFIX}cblas_dgemm${NUMPY_BLASIUS_BLAS_SUFFIX}"
    echo "One environment configuration feeds one width slot — here, ILP64."
    step "example_dense_dispatch --ilp64"
    BLASIUS_LOG=info \
        BLASIUS_BLAS_LIB="$NUMPY_BLASIUS_BLAS_LIB" \
        BLASIUS_BLAS_PREFIX="$NUMPY_BLASIUS_BLAS_PREFIX" \
        BLASIUS_BLAS_SUFFIX="$NUMPY_BLASIUS_BLAS_SUFFIX" \
        BLASIUS_INDEX_WIDTH=ilp64 \
        "$bin/example_dense_dispatch" --ilp64

    bold "path 4 — programmatic: both widths pinned in one process"
    echo "scipy's LP64 build and numpy's ILP64 build, side by side."
    "$bin/example_programmatic_provider" \
        "${SCIPY_BLASIUS_BLAS_LIB},prefix=${SCIPY_BLASIUS_BLAS_PREFIX},suffix=${SCIPY_BLASIUS_BLAS_SUFFIX}" \
        "${NUMPY_BLASIUS_BLAS_LIB},prefix=${NUMPY_BLASIUS_BLAS_PREFIX},suffix=${NUMPY_BLASIUS_BLAS_SUFFIX}"

    bold "path 5 — LD_PRELOAD (BLASius::override: weak forwarders a preload overrides)"
    local preload
    # No early `exit` in awk: under `pipefail` that would SIGPIPE ldconfig.
    preload="$(ldconfig -p 2>/dev/null |
        awk '/libopenblas\.so\.?[0-9]*$/ && !seen++ {print $NF}')"
    if [[ ! -x "$bin/example_preload_client" ]]; then
        echo "skipped: example_preload_client is not built (it needs a shared libblasius, BLASIUS_SHARED=ON)"
    elif [[ -n "${preload:-}" && -e "$preload" ]]; then
        step "without LD_PRELOAD — BLASius dispatches (see the provider log line)"
        BLASIUS_LOG=info "$bin/example_preload_client"
        step "with LD_PRELOAD=$preload — no log line: the preload answered, not the forwarders"
        BLASIUS_LOG=info LD_PRELOAD="$preload" "$bin/example_preload_client"
    else
        echo "skipped: no system libopenblas.so found"
    fi

    bold "path 6 — link-time override (system BLAS ahead of BLASius::compat on the link line)"
    if [[ -x "$bin/example_strong_link" ]]; then
        echo "Same source as example 1, linked against the system BLAS first."
        echo "The CBLAS/LAPACKE calls never touch the dispatch table; the provider"
        echo "log line at the end comes from blasius_get_num_threads(), which is a"
        echo "BLASius endpoint and therefore always does."
        BLASIUS_LOG=info "$bin/example_strong_link" --lp64
    else
        echo "skipped: example_strong_link is not built (no system BLAS found at configure time)"
    fi

    bold "path 7 — oneMKL (pip-installed or system), LP64"
    if [[ -n "${MKL_BLASIUS_BLAS_LIB:-}" ]]; then
        echo "lib: $MKL_BLASIUS_BLAS_LIB"
        echo "Symbols are unmangled, so the path alone is enough. The word 'mkl'"
        echo "works too, when MKLROOT names the folder above lib/."
        step "example_dense_dispatch --lp64"
        BLASIUS_LOG=info BLASIUS_BLAS_LIB="$MKL_BLASIUS_BLAS_LIB" \
            "$bin/example_dense_dispatch" --lp64
    else
        echo "skipped: no oneMKL found (pip install mkl, or install oneAPI)"
    fi

    bold "path 8 — oneMKL ILP64 through the _64 entry points"
    if [[ -n "${MKL64_BLASIUS_BLAS_LIB:-}" ]]; then
        echo "oneMKL exports both widths from one library: cblas_dgemm (LP64) and"
        echo "cblas_dgemm_64 (ILP64). Selecting the ILP64 slot is therefore just a"
        echo "suffix, with no MKL_INTERFACE_LAYER involved."
        echo "symbols: cblas_dgemm${MKL64_BLASIUS_BLAS_SUFFIX}"
        step "example_dense_dispatch --ilp64"
        BLASIUS_LOG=info \
            BLASIUS_BLAS_LIB="$MKL64_BLASIUS_BLAS_LIB" \
            BLASIUS_BLAS_SUFFIX="$MKL64_BLASIUS_BLAS_SUFFIX" \
            BLASIUS_INDEX_WIDTH=ilp64 \
            "$bin/example_dense_dispatch" --ilp64
    else
        echo "skipped: no oneMKL found"
    fi

    bold "path 9 — both widths on oneMKL, pinned programmatically"
    if [[ -n "${MKL_BLASIUS_BLAS_LIB:-}" && -n "${MKL64_BLASIUS_BLAS_LIB:-}" ]]; then
        "$bin/example_programmatic_provider" \
            "${MKL_BLASIUS_BLAS_LIB},prefix=,suffix=" \
            "${MKL64_BLASIUS_BLAS_LIB},prefix=,suffix=${MKL64_BLASIUS_BLAS_SUFFIX}"
    else
        echo "skipped: no oneMKL found"
    fi

    bold "counting calls (a provider that wraps another one)"
    local counting
    counting="$(find "$bin" -name 'libexample_counting_provider.*' -print -quit)"
    if [[ -n "$counting" ]]; then
        step "example_dense_dispatch, unchanged; the counts are printed at exit"
        BLASIUS_DENSE_LP64_PROVIDER="$counting" \
            BLASIUS_DENSE_ILP64_PROVIDER="$counting,suffix=_64" \
            "$bin/example_dense_dispatch"
        step "example_counting_client: exact counts from several threads"
        "$bin/example_counting_client" "$counting"
    else
        echo "skipped: the counting provider is not built (it needs a shared libblasius, BLASIUS_SHARED=ON)"
    fi

    bold "sparse surface (BLASius-owned, provider-selected)"
    step "reference provider (built in, always available)"
    BLASIUS_SPARSE_PROVIDER=reference "$bin/example_sparse_csr"
    if [[ -n "${MKL_BLASIUS_BLAS_LIB:-}" ]]; then
        step "oneMKL inspector-executor provider (opt-in)"
        BLASIUS_LOG=info BLASIUS_SPARSE_PROVIDER="$MKL_BLASIUS_BLAS_LIB" \
            "$bin/example_sparse_csr"
    fi

    bold "external consumer (installed package + find_package)"
    echo "Running under scipy's wheel BLAS to show configuration is orthogonal"
    echo "to how the library was consumed."
    BLASIUS_LOG=info \
        BLASIUS_BLAS_LIB="$SCIPY_BLASIUS_BLAS_LIB" \
        BLASIUS_BLAS_PREFIX="$SCIPY_BLASIUS_BLAS_PREFIX" \
        "$build_external/example_external_consumer"
}

case "${1:-all}" in
    --venv)
        setup_venv
        ;;
    --build)
        setup_venv
        build_all
        ;;
    --bench)
        setup_venv
        build_all
        "$here/bench/run_benchmarks.sh"
        ;;
    all)
        setup_venv
        load_providers
        build_all
        run_all
        bold "benchmarks"
        "$here/bench/run_benchmarks.sh"
        bold "done"
        ;;
    *)
        echo "usage: $0 [--venv|--build|--bench]" >&2
        exit 2
        ;;
esac
