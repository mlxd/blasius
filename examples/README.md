# Examples

Working programs that show the two ways to build against BLASius, and each way to choose the
provider that serves them. If you have not built BLASius yet, start with the
[usage guide](../docs/USAGE.md); come here to see a whole program, or to compare providers on your
machine.

One script builds and runs everything. It needs Linux, a network connection for the first run, and
what [a BLASius build](../docs/USAGE.md) needs:

```sh
examples/run_examples.sh            # everything: examples, then benchmarks
examples/run_examples.sh --build    # build only
examples/run_examples.sh --bench    # build, then benchmarks only
examples/run_examples.sh --venv     # create the Python environment only
```

The script makes a Python environment with NumPy, SciPy and, if it can, oneMKL, for the BLAS
libraries they bring. It then builds both example sets and runs each example on several providers,
with `BLASIUS_LOG=info` so that you see which one was chosen. It uses `/usr/bin/python3.14`; name
another Python in `PYTHON_BIN`.

## Layout

| Path | What it shows |
|------|---------------|
| [internal/](internal/) | BLASius as a subproject: `add_subdirectory`, then link `blasius` |
| [external/](external/) | BLASius as an installed package: `find_package(BLASius)`, then link `BLASius::blasius` |
| [bench/](bench/) | One kernel, three binding modes, every provider: see [Benchmarks](#benchmarks) |
| [python/blas_paths.py](python/blas_paths.py) | Finds the BLAS libraries on the machine (wheel-bundled, pip-installed oneMKL, system) and reports each one's symbol mangling |
| [tutorials/](tutorials/) | One workload, Gaussian process regression, in C, C++, Fortran, Rust, Julia and Python; the [tutorials](../docs/tutorials/index.md) go through it |
| [demos/](demos/) | One job timed on every library, and with the fastest library for each step, in C; [its page](../docs/tutorials/library-per-step.md) says how that went |
| [run_examples.sh](run_examples.sh) | Builds everything and runs each example under every provider path |

The script writes `.venv/`, `build/`, `install/` and `build-external/` here; git ignores them.

## Build against BLASius: internal and external

**Internal**, with the source tree inside yours, for example as a submodule:

```cmake
add_subdirectory(blasius)
target_link_libraries(my_app PRIVATE BLASius::blasius)
```

The `BLASius::blasius` target carries the public include directory and `libblasius`
(dispatch + sparse), for the C API and for the header-only C++ wrapper
(`<blasius/blasius.hpp>`) alike: the wrapper calls only libblasius's exported C
functions, so no example links anything internal. Build the
in-tree examples with `-DBLASIUS_EXAMPLES=ON`, or configure `examples/` directly
as its own project: [examples/CMakeLists.txt](CMakeLists.txt) detects which
case it is in and pulls the parent project in when needed.

```sh
cmake -B build -DBLASIUS_EXAMPLES=ON && cmake --build build -j8    # from the top
cmake -B build -S examples && cmake --build build -j8            # standalone
```

**External**, from an installed package:

```sh
cmake -B build -S . && cmake --build build -j8
cmake --install build --prefix /tmp/blasius-prefix

cmake -B ext-build -S examples/external -DCMAKE_PREFIX_PATH=/tmp/blasius-prefix
cmake --build ext-build
```

```cmake
find_package(BLASius 0.2 REQUIRED)
target_link_libraries(my_app PRIVATE BLASius::blasius)
```

The installed package has the C headers and the header-only C++20 wrapper. libblasius exports a C
ABI only (ADR 0005); the wrapper is compiled into each Consumer.
[external/consume_installed.cpp](external/consume_installed.cpp) uses the dense,
thread-control and sparse C surfaces to prove it, and
[internal/programmatic_provider.cpp](internal/programmatic_provider.cpp) the
C++ wrapper.

## Choose the provider

Five ways to decide what runs the arithmetic, in the order BLASius resolves them. Only the first
three ask anything of the *program*; whoever launches it decides the rest. A configuration file and
a Consumer default come between 4 and 5, and have no example here
([CONFIGURATION.md](../docs/CONFIGURATION.md)).

| # | Path | Set by | Example |
|---|------|--------|---------|
| 1 | A provider ahead of BLASius on the link line | link order | `example_strong_link` |
| 2 | `LD_PRELOAD`, for a program that links `BLASius::override` | launcher | `example_preload_client` |
| 3 | `blasius::set_provider()` (C++ wrapper) | the program | `example_programmatic_provider` |
| 4 | `BLASIUS_DENSE_PROVIDER` and its per-width forms | launcher | `example_dense_dispatch` |
| 5 | Default search: the Shipped baseline | nothing | `example_dense_dispatch` |

The sparse provider is a choice of its own, `BLASIUS_SPARSE_PROVIDER`; `example_sparse_csr` shows it.

The commands below run from the top of the repository, after `examples/run_examples.sh --build`:

```sh
bin=examples/build/examples/internal
$bin/example_dense_dispatch                                     # the Shipped baseline
BLASIUS_DENSE_PROVIDER=openblas $bin/example_dense_dispatch     # the system's OpenBLAS, for LP64
```

### Providers on this machine

`python/blas_paths.py` lists what it finds. It asks each library for its symbols with `dlsym`
instead of reading the file name, so it prints what the loader will see. A library with several
manglings is listed once per index width.

```sh
examples/.venv/bin/python examples/python/blas_paths.py
```

| Source | Library | Symbols | Width |
|--------|---------|---------|-------|
| system OpenBLAS | `libopenblas.so.0` | `cblas_dgemm` | LP64 |
| SciPy wheel | `scipy.libs/libscipy_openblas-*.so` | `scipy_cblas_dgemm` | LP64 |
| NumPy wheel | `numpy.libs/libscipy_openblas64_-*.so` | `scipy_cblas_dgemm64_` | ILP64 |
| `pip install mkl` | `<venv>/lib/libmkl_rt.so.3` | `cblas_dgemm` | LP64 |
| " | " | `cblas_dgemm_64` | ILP64 |

### The OpenBLAS inside the NumPy and SciPy wheels

These two show what Symbol mangling is for. The wheels rename their private OpenBLAS so that it
can't collide with a system BLAS: a `scipy_` prefix, and a `64_` suffix on the ILP64 build. With
`--env`, the script prints a library's path, prefix and suffix as shell variables, from which you
make provider spec text:

```sh
eval "$(examples/.venv/bin/python examples/python/blas_paths.py --env scipy)"
scipy_blas="$BLASIUS_BLAS_LIB,prefix=$BLASIUS_BLAS_PREFIX,suffix=$BLASIUS_BLAS_SUFFIX"
eval "$(examples/.venv/bin/python examples/python/blas_paths.py --env numpy)"
numpy_blas="$BLASIUS_BLAS_LIB,prefix=$BLASIUS_BLAS_PREFIX,suffix=$BLASIUS_BLAS_SUFFIX"
```

LP64 and ILP64 are independent Slots, so one process can use SciPy's LP64 build and NumPy's ILP64
build at the same time. Each Slot has its own variable:

```sh
BLASIUS_DENSE_LP64_PROVIDER="$scipy_blas" BLASIUS_DENSE_ILP64_PROVIDER="$numpy_blas" $bin/example_dense_dispatch
```

A program can set both itself:

```sh
$bin/example_programmatic_provider "$scipy_blas" "$numpy_blas"
```

The example turns each argument into a `blasius::provider_spec` with `provider_spec::parse`, and
passes it to `blasius::set_provider(blasius::dense_lp64, spec)` (or `dense_ilp64`).

This is about using the wheels' library in your own program. To serve NumPy and SciPy themselves
through BLASius, see [DROP_IN.md](../docs/DROP_IN.md).

### oneMKL

oneMKL is for Linux x86_64. The word `mkl` finds an installed oneAPI by itself. For a `pip install
mkl`, `MKLROOT` says where it is:

```sh
MKLROOT="$PWD/examples/.venv" BLASIUS_DENSE_ALL_PROVIDER=mkl $bin/example_dense_dispatch
```

- **Both widths come out of one library.** From 2022.2.0 on, oneMKL has the ILP64 names
  (`cblas_dgemm_64`, `LAPACKE_dgesv_64`) beside the LP64 ones, so no `MKL_INTERFACE_LAYER` is
  needed. The word `mkl` knows the suffix; with a path, state it:

  ```sh
  mkl="$PWD/examples/.venv/lib/libmkl_rt.so.3"
  BLASIUS_DENSE_ILP64_PROVIDER="$mkl,suffix=_64" $bin/example_dense_dispatch --ilp64
  ```

- **The pip wheel's file name has a version.** It installs `libmkl_rt.so.3` with no
  `libmkl_rt.so` link. The word `mkl` looks for versioned names too; code that opens
  `libmkl_rt.so` by name won't find it.
- **It is a sparse provider too,** from 2024.1 on:

  ```sh
  MKLROOT="$PWD/examples/.venv" BLASIUS_SPARSE_PROVIDER=mkl $bin/example_sparse_csr
  ```

  That Adapter is experimental, and its test is skipped where no oneMKL is installed. With oneMKL
  2026.1, the products, triangular solves and conversions it serves matched the reference results in
  every datatype and format, at both index widths, for every `op` and layout, and after
  `blasius_sparse_values_changed`, with and without `blasius_sparse_optimize`.

### `LD_PRELOAD` and link-time override

`libblasius` exports only `blasius_*` names (ADR 0002), so both overrides need a
library that carries the standard names, and the source asks for them with
`#define BLASIUS_COMPAT` before including `blasius.h`:

- `example_strong_link` links the system BLAS, then `BLASius::compat`, then
  `BLASius::blasius`. The provider is first on the link line, so its `cblas_*`
  definitions win at zero cost and the compat trampolines are never pulled in
  for the names it defines.
- `example_preload_client` links `BLASius::override`, whose weak forwarders leave
  the reference dynamic. `LD_PRELOAD=<provider>` then answers the call, and
  without it the forwarder tail-calls into BLASius's dispatch. It needs a shared
  `libblasius`.

## Counting calls

`example_counting_provider` is a provider library that wraps another provider and counts the calls
to each routine. It needs no change to the program or to `libblasius`: you select it like any other
provider, and it prints the counts to stderr when the process exits.

```sh
BLASIUS_DENSE_LP64_PROVIDER="$PWD/$bin/libexample_counting_provider.so" $bin/example_dense_dispatch --lp64
```

```text
counting provider: LAPACKE_dgesv 1
counting provider: cblas_dgemm 1
counting provider: cblas_ddot 1
```

It passes every call on to the Shipped baseline. To count for another provider, name it with spec
text:

```sh
BLASIUS_COUNTED_LP64_PROVIDER=/usr/lib/libopenblas.so.0 \
BLASIUS_DENSE_LP64_PROVIDER="$PWD/$bin/libexample_counting_provider.so" $bin/example_dense_dispatch --lp64
```

One library serves both widths. For ILP64, select it with the suffix `_64`; the wrapped provider is
then the one in `BLASIUS_COUNTED_ILP64_PROVIDER`:

```sh
BLASIUS_DENSE_ILP64_PROVIDER="$PWD/$bin/libexample_counting_provider.so,suffix=_64" $bin/example_dense_dispatch --ilp64
```

Calls through BLASius are counted, from any thread. BLAS calls that a provider makes inside a LAPACK
routine are not. After a Swap to another provider nothing is counted and nothing of the counting
provider is left in the call path. [internal/counting_client.cpp](internal/counting_client.cpp)
checks all of this with eight threads, and reads the counts while it runs.

**It hides the wrapped provider from BLASius.** BLASius sees only the counting provider, so while
it is Active:

- `blasius_set_num_threads()` does not control the wrapped provider's threads: the Slot reports no
  thread control, and the call returns `BLASIUS_STATUS_UNSUPPORTED` when no other provider can take
  the count. BLASius still records the count, and it may take effect later, when a routine is called
  for the first time. Set the thread count with the wrapped provider's own variable instead, such as
  `OPENBLAS_NUM_THREADS`, `OMP_NUM_THREADS` or `MKL_NUM_THREADS`.
- `blasius_get_slot_info()` and `blasius_get_coverage()` describe the counting provider. The wrapped
  provider's Gaps are still served by the Baseline provider, but the report doesn't show them.
- A routine that neither the wrapped provider nor the Baseline provider has ends the process with
  a message.
- Calls by a Fortran name, such as `blasius_dgemm_`, are not counted and don't reach the wrapped
  provider: the counting provider has C names only, so the Baseline provider serves them. The
  exceptions are `cdotc`, `cdotu`, `zdotc` and `zdotu`, which BLASius calls through CBLAS.

It needs a shared `libblasius`, the same one the program uses.

## Benchmarks

```sh
examples/bench/run_benchmarks.sh                          # 1 thread, n = 256, 512 and 1024
examples/bench/run_benchmarks.sh --threads=8 --reps=9
examples/bench/run_benchmarks.sh --csv=results.csv
```

[bench/blas_bench.c](bench/blas_bench.c) is one kernel source compiled three
ways, so the only thing that differs between the binaries is **how the BLAS
call is bound**:

| Mode | Binding | BLASius involved |
|------|---------|------------------|
| `static` | provider on the link line, direct call through the PLT | no |
| `dynamic` | the program `dlopen`s + `dlsym`s the provider itself, calls through a function pointer | no |
| `dispatched` | stub → the width's Active provider table → cached symbol | yes |

Two kernels at opposite ends of the work-per-call scale: `dgemm` (O(n³), so it
measures the *provider*: per-call overhead is noise) and `ddot` on a
64-element vector (O(n), so it measures the *binding*: per-call overhead is
most of the number). Plus the two startup costs: `bind` (explicit binding work)
and `firstcall` (the first BLAS call, which is where BLASius' lazy provider
load lands).

Measured on a Ryzen 7 5800X3D, 1 thread, best-of-9, gcc `-O2`:

```
                             dgemm 256   dgemm 512  dgemm 1024     ddot 64        bind   firstcall
                               GFLOP/s     GFLOP/s     GFLOP/s     ns/call          ms          ms
--------------------------------------------------------------------------------------------------
static/openblas-system          46.681      46.327      46.565      13.433       0.000       0.013
static/mkl                      43.986      45.103      47.611      22.206       0.000       5.234
dynamic/openblas-system         47.161      46.530      47.468      13.555       2.187       0.009
dynamic/scipy                   47.960      47.150      47.492      11.672       1.243       0.005
dynamic/mkl                     44.097      45.381      47.425      21.698       0.724       5.138
dispatched/default-search       47.244      46.672      46.880      15.191       0.000       2.602
dispatched/openblas-system      46.900      46.252      47.282      14.824       0.000       2.503
dispatched/scipy                47.745      46.746      45.971      12.756       0.000       0.974
dispatched/mkl                  43.609      44.310      47.338      23.187       0.000       5.827
```

How to read it:

- **dgemm is flat across binding modes.** Same provider, same GFLOP/s to within
  noise whether it was linked, dlopen'd or dispatched. For anything with O(n³)
  work per call, the dispatch layer is free.
- **ddot costs a few nanoseconds more dispatched** than the same provider bound directly.
  The `dispatched` rows in this column understate it: they were measured before each call
  also checked the per-thread thread count.
  [Known limitations](../docs/FAILURES.md#known-limitations) gives the current cost, about 3 ns.
- **Startup moves, it doesn't vanish.** `dynamic` pays 0.7 to 2.2 ms up front at
  `dlopen`; `dispatched` pays 1.0 to 5.8 ms at the first BLAS call instead; oneMKL is
  the expensive one to initialise either way.
- **Provider choice barely matters here.** OpenBLAS and oneMKL land within 10%
  of each other on square `dgemm` on this machine. That is a property of *this*
  CPU and shape, not a general result, and the reason to be able to
  swap the provider without rebuilding.

Some cells are structurally impossible rather than merely absent: there is no
`static/scipy` row because the wheel exports `scipy_cblas_dgemm`, and no linker
will match that to a `cblas_dgemm` reference. A mangled provider is reachable
only through dlsym-with-mangling or through BLASius.

### Pinning threads for a fair comparison

`run_benchmarks.sh` sets `OMP_NUM_THREADS`, `OPENBLAS_NUM_THREADS` and
`MKL_NUM_THREADS` as well as calling the in-process API. Each runtime reads its
variable before its thread pool exists, so the count holds
even for a provider whose control API does nothing.
