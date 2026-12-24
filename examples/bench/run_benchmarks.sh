#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Run the binding-mode x provider benchmark matrix and print a comparison table.
#
#   ./run_benchmarks.sh                 default sizes, 1 thread
#   ./run_benchmarks.sh --threads=8
#   ./run_benchmarks.sh --sizes=512,1024 --reps=7
#   ./run_benchmarks.sh --csv=results.csv
#
# Expects the examples to have been built already (examples/run_examples.sh
# --build, or cmake -DBLASIUS_EXAMPLES=ON).
#
# Thread pinning is done with environment variables rather than the in-process
# control APIs. That is not laziness: a distribution OpenBLAS built against
# OpenMP exports openblas_set_num_threads() as a no-op while
# openblas_get_num_threads() still echoes the value back, so an in-process
# "set" can silently fail and take the comparison with it. The env vars are
# read by each runtime before its thread pool exists, so they always hold.

set -uo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
examples="$(dirname "$here")"

build="${BLASIUS_EXAMPLE_BUILD:-$examples/build}"
bin="$build/examples/bench"
venv="$examples/.venv"
python="$venv/bin/python"
paths="$examples/python/blas_paths.py"

threads=1
sizes=256,512,1024
reps=5
dot_n=64
csv_out=""

for arg in "$@"; do
    case "$arg" in
        --threads=*) threads="${arg#*=}" ;;
        --sizes=*) sizes="${arg#*=}" ;;
        --reps=*) reps="${arg#*=}" ;;
        --dot-n=*) dot_n="${arg#*=}" ;;
        --csv=*) csv_out="${arg#*=}" ;;
        --csv)
            csv_out="$here/results.csv"
            ;;
        *)
            echo "usage: $0 [--threads=N] [--sizes=a,b,c] [--reps=N] [--dot-n=N] [--csv[=FILE]]" >&2
            exit 2
            ;;
    esac
done

if [[ ! -x "$bin/bench_dispatched" ]]; then
    echo "benchmarks not built: run $examples/run_examples.sh --build first" >&2
    exit 1
fi

bold() { printf '\n\033[1m== %s\033[0m\n' "$*"; }

results="$(mktemp)"
trap 'rm -f "$results"' EXIT

common=(--sizes="$sizes" --reps="$reps" --dot-n="$dot_n" --threads="$threads" --csv)

# Pin every threading runtime we might land on, before any of them starts.
export OMP_NUM_THREADS="$threads"
export OPENBLAS_NUM_THREADS="$threads"
export MKL_NUM_THREADS="$threads"

# run_case <executable> <label> [env assignments...]
run_case() {
    local exe="$1" label="$2"
    shift 2
    if [[ ! -x "$exe" ]]; then
        printf '  %-28s skipped (not built)\n' "$label"
        return
    fi

    local output status
    output="$(env "$@" "$exe" "${common[@]}" --label="$label" 2>/dev/null)"
    status=$?

    if [[ -z "$output" ]]; then
        printf '  %-28s FAILED (exit %d, no output)\n' "$label" "$status"
        return
    fi
    printf '%s\n' "$output" >>"$results"

    if [[ $status -ne 0 ]]; then
        # Results are printed before teardown, so a non-zero status here means
        # the process died on the way out, after measuring.
        printf '  %-28s ok (exit %d during teardown)\n' "$label" "$status"
    else
        printf '  %-28s ok\n' "$label"
    fi
}

# Provider environment, discovered by blas_paths.py.
provider_env() {
    local name="$1" width="${2:-lp64}"
    "$python" "$paths" --env "$name" --width "$width" 2>/dev/null | tr '\n' ' '
}

declare -A PROVIDER_LIB PROVIDER_PREFIX PROVIDER_SUFFIX
for name in scipy mkl openblas-system; do
    block="$("$python" "$paths" --env "$name" --width lp64 2>/dev/null)" || continue
    [[ -z "$block" ]] && continue
    eval "$block"
    PROVIDER_LIB[$name]="$BLASIUS_BLAS_LIB"
    PROVIDER_PREFIX[$name]="$BLASIUS_BLAS_PREFIX"
    PROVIDER_SUFFIX[$name]="$BLASIUS_BLAS_SUFFIX"
    unset BLASIUS_BLAS_LIB BLASIUS_BLAS_PREFIX BLASIUS_BLAS_SUFFIX BLASIUS_INDEX_WIDTH
done

echo "sizes=$sizes reps=$reps dot-n=$dot_n threads=$threads"
echo "providers: ${!PROVIDER_LIB[*]}"

bold "static — provider bound at link time, no BLASius"
echo "Only unmangled providers can appear here: the scipy/numpy wheel builds"
echo "export scipy_cblas_dgemm, which no linker will match to cblas_dgemm."
run_case "$bin/bench_static_openblas" "static/openblas-system"
run_case "$bin/bench_static_mkl" "static/mkl"

bold "dynamic — hand-rolled dlopen + dlsym, no BLASius"
for name in "${!PROVIDER_LIB[@]}"; do
    run_case "$bin/bench_dynamic" "dynamic/$name" \
        "BLASIUS_BLAS_LIB=${PROVIDER_LIB[$name]}" \
        "BLASIUS_BLAS_PREFIX=${PROVIDER_PREFIX[$name]}" \
        "BLASIUS_BLAS_SUFFIX=${PROVIDER_SUFFIX[$name]}"
done

bold "dispatched — BLASius stub -> Active provider table"
run_case "$bin/bench_dispatched" "dispatched/default-search"
for name in "${!PROVIDER_LIB[@]}"; do
    run_case "$bin/bench_dispatched" "dispatched/$name" \
        "BLASIUS_BLAS_LIB=${PROVIDER_LIB[$name]}" \
        "BLASIUS_BLAS_PREFIX=${PROVIDER_PREFIX[$name]}" \
        "BLASIUS_BLAS_SUFFIX=${PROVIDER_SUFFIX[$name]}"
done

if [[ -n "$csv_out" ]]; then
    { echo "binding,provider,threads,kernel,size,metric,value"; cat "$results"; } >"$csv_out"
    echo "csv written to $csv_out"
fi

bold "results"
"$python" - "$results" <<'PYEOF'
import collections
import sys

rows = []
with open(sys.argv[1]) as handle:
    for line in handle:
        parts = line.strip().split(",")
        if len(parts) != 7:
            continue
        binding, provider, threads, kernel, size, metric, value = parts
        rows.append((binding, provider, kernel, int(size), metric, float(value)))

if not rows:
    print("no results")
    raise SystemExit(1)

# Column order follows the order kernels were measured in.
columns, seen = [], set()
for _, _, kernel, size, metric, _ in rows:
    key = (kernel, size, metric)
    if key not in seen:
        seen.add(key)
        columns.append(key)

table = collections.defaultdict(dict)
order = []
for binding, provider, kernel, size, metric, value in rows:
    if provider not in table:
        order.append(provider)
    table[provider][(kernel, size, metric)] = value


def header(kernel, size, metric):
    if kernel in ("bind", "firstcall"):
        return kernel
    return f"{kernel} {size}"


label_width = max(len(p) for p in order) + 2
head = "".join(f"{header(*c):>14}" for c in columns)
print(f"{'':<{label_width}}{head}")
units = "".join(f"{c[2]:>14}" for c in columns)
print(f"{'':<{label_width}}{units}")
print("-" * (label_width + 14 * len(columns)))

for provider in order:
    cells = "".join(f"{table[provider].get(c, float('nan')):>14.3f}" for c in columns)
    print(f"{provider:<{label_width}}{cells}")

print()
print("dgemm: higher is better (GFLOP/s) — this measures the provider.")
print("ddot / bind / firstcall: lower is better — this measures the binding.")
PYEOF
