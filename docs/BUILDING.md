# Building BLASius

This page is for building and installing BLASius itself: the compilers, a build without a
network, every CMake option, and the forms the Shipped baseline comes in. For a first build,
start with [USAGE.md](USAGE.md). To use BLASius in your own project, see
[CONSUMING.md](CONSUMING.md).

```sh
cmake -B build
cmake --build build -j8
cmake --install build --prefix <prefix>
```

This needs CMake 3.24 or newer (3.25 for the presets in `CMakePresets.json`), a C compiler, a
C++20 compiler and Python 3.9 or newer; gcc and clang are tested. On Linux it also needs [a Fortran
compiler](#the-fortran-compiler).

Python generates part of the source when you configure, in a few seconds and with its standard
library alone. CMake takes the `python3` on your `PATH`; `-DBLASIUS_PYTHON_EXE=<path>` names another.
An installed BLASius has the generated files, so using one needs no Python. If you have none for the
build either, take [a release that is already built](#without-python).

The build type is `Release`. To change it, pass `-DCMAKE_BUILD_TYPE=Debug`, `RelWithDebInfo`, or
`None` for no flags of CMake's own.

## Without Python

A build needs Python, but you may not need a build. From 0.2.0 on, each
[release on GitHub](https://github.com/mlxd/blasius/releases) has an archive for C, C++, Rust and Fortran, with
the libraries, the headers, the CMake package, the pkg-config files and the source of the Fortran modules.
There is one for each platform we have a wheel for:

| Archive | Runs on |
|---|---|
| `blasius-X.Y.Z-linux-x86_64.tar.gz`, `blasius-X.Y.Z-linux-aarch64.tar.gz` | Linux with glibc 2.28 or newer |
| `blasius-X.Y.Z-macos-arm64.tar.gz` | macOS 15 or newer, on Apple Silicon |

Unpack it where you like, and tell pkg-config where that is:

```sh
tar -xzf blasius-X.Y.Z-linux-x86_64.tar.gz
export PKG_CONFIG_PATH="$PWD/blasius-X.Y.Z-linux-x86_64/lib/pkgconfig"
cc main.c $(pkg-config --cflags --libs blasius) -Wl,-rpath,"$(pkg-config --variable=libdir blasius)" -o main
```

For CMake, pass `-DCMAKE_PREFIX_PATH=<the unpacked folder>`, and `find_package(BLASius)` finds it.
[CONSUMING.md](CONSUMING.md) has the rest, which is the same as for a BLASius you built.

You can move or rename the folder. Link your programs again after that: they remember where they found
`libblasius`. To check a download, put `SHA256SUMS` from the same release next to it and run
`sha256sum --check --ignore-missing SHA256SUMS` (`shasum -a 256` in place of `sha256sum` on a Mac).

## The Fortran compiler

On Linux, BLASius builds LAPACK from its Fortran source, so you need a Fortran compiler.
The default is **LLVM Flang**, 20 or newer. It is the preferred compiler, and the published
wheels are built with it. Put `flang` or `flang-new` on your `PATH`:

| Distribution | Package |
|---|---|
| Debian 13 (trixie) | `flang-20` from apt.llvm.org (trixie's own `flang-19` is too old); then `PATH=/usr/lib/llvm-20/bin:$PATH` |
| Ubuntu, or Debian/Ubuntu from apt.llvm.org | `flang-<N>`, with `<N>` 20 or higher (same `PATH` note) |
| Fedora | `flang` |
| Arch, Manjaro | `flang` (AUR) |
| Homebrew | `flang` |
| conda-forge (x86_64) | `flang` |

**Opt-in: gfortran.** If you can't use Flang, you can choose gfortran for your own build:

```sh
cmake -B build -DBLASIUS_FORTRAN_COMPILER=gfortran
```

The result needs `libgfortran` at run time ([LICENSING.md](LICENSING.md#blasius_lgpl_deps)).
BLASius never chooses gfortran by itself on Linux: without Flang, configure stops and tells
you your options.

You need no Fortran compiler:

- on macOS, where the Shipped baseline has OpenBLAS's C translation of LAPACK;
- with a prebuilt baseline (`-DBLASIUS_BASELINE_DIR=<folder>`) or none (`-DBLASIUS_BASELINE_LINK=none`);
- with `-DBLASIUS_LAPACK_FLAVOUR=C`, which builds the C translation on Linux too. Prefer
  a Fortran compiler if you can: the C version has known defects (complex test programs
  crash, and a few routines return the wrong `INFO`).

## Building offline

A default build downloads two source archives, Reference-LAPACK and OpenBLAS. To build
without a network, download them first and tell CMake where they are:

```sh
curl -L -o lapack.tar.gz https://github.com/Reference-LAPACK/lapack/archive/refs/tags/v3.12.1.tar.gz
curl -L -o openblas.tar.gz https://github.com/OpenMathLib/OpenBLAS/releases/download/v0.3.34/OpenBLAS-0.3.34.tar.gz
cmake -B build -DBLASIUS_LAPACK_SRC=lapack.tar.gz -DBLASIUS_OPENBLAS_SRC=openblas.tar.gz
```

Each option also takes the folder you unpacked the archive into.

- `BLASIUS_LAPACK_SRC` is not needed with `-DBLASIUS_FORTRAN_ADAPTERS=OFF`. That build then has no
  `blasius_lp64` and `blasius_ilp64` [Fortran modules](API_FORTRAN.md#the-fortran-modules), which are
  generated from it; give it the archive if you want them.
- `BLASIUS_OPENBLAS_SRC` is not needed with `-DBLASIUS_BASELINE_DIR=<folder>` or `-DBLASIUS_BASELINE_LINK=none`.

The options work the same way when BLASius is [built inside your project](CONSUMING.md#build-in-place).

## CMake options

**Sources and the Shipped baseline**

| Option | Default | Effect |
|--------|---------|--------|
| `BLASIUS_LAPACK_SRC` | empty: download it | The Reference-LAPACK source for an [offline build](#building-offline): the `.tar.gz`, or the folder it unpacks to |
| `BLASIUS_OPENBLAS_SRC` | empty: download it | The OpenBLAS source, in the same two forms |
| `BLASIUS_PYTHON_EXE` | empty: `python3` on `PATH` | The Python, 3.9 or newer, that generates sources during configure |
| `BLASIUS_BASELINE_DIR` | empty: build it | A prebuilt Shipped baseline (`lib/blasius` from `tools/ci/baseline.py`). It skips the OpenBLAS build and needs no Fortran compiler |
| `BLASIUS_BASELINE_LINK` | `shared` (`embedded` when `BLASIUS_SHARED=OFF`) | [How the Shipped baseline is delivered](#how-the-shipped-baseline-is-delivered): `shared`, `embedded` or `none` |
| `BLASIUS_BASELINE_WIDTHS` | `both` | The index widths of the Shipped baseline: `lp64`, `ilp64` or `both` |
| `BLASIUS_BASELINE_THREADING` | empty: `pthreads`, or what a prebuilt baseline has | The threads of the Shipped baseline: `pthreads`, `openmp` or `serial` ([DEVELOPMENT.md](DEVELOPMENT.md#shipped-baseline-build-flags)) |
| `BLASIUS_BASELINE_JOBS` | `8` | Parallel jobs of the OpenBLAS build |
| `BLASIUS_LAPACK_FLAVOUR` | `Fortran` on Linux x86_64 and aarch64, `C` elsewhere | The Shipped baseline's LAPACK: `Fortran` (the reference Fortran source) or `C` (OpenBLAS's C translation, `C_LAPACK`) |
| `BLASIUS_FORTRAN_COMPILER` | empty: `flang` on Linux, else `gfortran` | [The Fortran compiler](#the-fortran-compiler): `flang` (LLVM Flang 20 or newer) or `gfortran`. An explicit `CMAKE_Fortran_COMPILER` or `FC` also works, and its kind must agree. A missing or too old Flang is a configure error, never a fallback |
| `BLASIUS_LGPL_DEPS` | `warn` | What configure does when the Shipped baseline needs an LGPL library without a runtime exception (`libquadmath`): `warn`, `quiet` or `refuse`. It never acts at run time. See [LICENSING.md](LICENSING.md#blasius_lgpl_deps) |

**The library**

| Option | Default | Effect |
|--------|---------|--------|
| `BLASIUS_SHARED` | `ON` | Build `libblasius` shared. The `preload` provider source and the override library need it. A parent's `BUILD_SHARED_LIBS` is ignored. A static build exports no symbols |
| `BLASIUS_FORTRAN_ADAPTERS` | `ON` | Build the LAPACKE and CBLAS Adapters, which serve a provider that has only Fortran routines ([CONFIGURATION.md](CONFIGURATION.md#where-lapacke-and-cblas-come-from)) |
| `BLASIUS_ADAPTER_PIN_SLOTS` | `2` | Pinned Adapter entry slots per index width, 0 to 64, about 1.3 MB of code each ([API_C.md](API_C.md#adapter-routes-and-pin-slots)) |
| `BLASIUS_CXX_STANDARD` | empty: 23 where the compiler has it, else 20 | The C++ standard that `libblasius` is built with |
| `BLASIUS_CCACHE` | `ON` | Use ccache when it is installed |

**Defaults compiled in**

| Option | Default | Effect |
|--------|---------|--------|
| `BLASIUS_CONFIG_DIR` | empty: `<libdir>/../etc/blasius` | The directory this build reads `blasius.toml` from, an absolute path. A choice at run time beats it ([CONFIGURATION.md](CONFIGURATION.md#where-the-configuration-file-is)) |
| `BLASIUS_AUTO_ORDER` | unset: the built-in table | The Best-available search order for this build's platform, as comma-separated provider words. Empty: `auto` goes to the Baseline provider. A run-time `auto_order` beats it. `-UBLASIUS_AUTO_ORDER` goes back to the table ([PROVIDERS.md §2.2](PROVIDERS.md#22-best-available-search-auto)) |
| `BLASIUS_PRELOAD_SOURCES` | `named;global` on Linux, `named` on macOS, empty on Windows | The `preload` provider sources compiled in ([CONFIGURATION.md](CONFIGURATION.md#ld_preload)). `global` is a configure error on macOS |

**What is built and installed beside the library**

| Option | Default | Effect |
|--------|---------|--------|
| `BLASIUS_INSTALL` | `ON`, also in a subproject | Register BLASius's `install()` rules, in [two components](CONSUMING.md#install-a-project-that-builds-blasius) |
| `BLASIUS_COMMAND` | `ON` | Build and install the `blasius` command: [`blasius info`](CONFIGURATION.md#what-a-machine-gets-blasius-info) and [`blasius bench`](PROVIDERS.md#23-ranking-this-machines-providers-blasius-bench) |
| `BLASIUS_BENCH_ON_INSTALL` | `OFF` | Run `blasius bench --write` at the end of `cmake --install`, which writes `<prefix>/etc/blasius/blasius.toml`, or the file in `BLASIUS_CONFIG_DIR`. Skipped with a Warning when cross-compiling or when `DESTDIR` is set; ignored in a wheel build. `BLASIUS_BENCH_INSTALL_ARGS` (a CMake list, e.g. `--budget;20`) adds arguments |
| `BLASIUS_CHECK_NAMES` | `ON` | Check shared libraries that link `BLASius::blasius` for [standard names nothing serves](CONSUMING.md#the-check-for-missing-libraries) |
| `BLASIUS_TESTS` | `OFF` (`ON` in the presets, but `lapack` and `wheels`) | Build the tests and register them with CTest. Downloads Catch2 |
| `BLASIUS_EXAMPLES` | `OFF` (`ON` in the presets, but `wheels`) | Build [the examples](../examples/README.md). Those that need nothing else run under CTest, label `example` |

`BLASIUS_TESTS` and the other options for working on BLASius itself (`BLASIUS_ENABLE_LINT`,
`BLASIUS_REGENERATE`, `BLASIUS_WHEEL_TESTS`, `BLASIUS_ENABLE_FUZZ`, `BLASIUS_ALLOC_MATRIX`,
`BLASIUS_LAPACK_TESTS`, `BLASIUS_BASELINE_TESTS`) exist only when BLASius is the top-level project.
[DEVELOPMENT.md](DEVELOPMENT.md) covers them.

## Targets

| Target | Type | Contents |
|--------|------|----------|
| `BLASius::blasius` | shared; static with `BLASIUS_SHARED=OFF` | The whole library: the CBLAS, LAPACKE, Fortran BLAS and LAPACK names with their `blasius_` prefix, dispatch, and sparse. The C++20 wrapper, `<blasius/blasius.hpp>`, is header-only and needs nothing more. ELF SONAME `libblasius.so.0.N` |
| `BLASius::compat`, `BLASius::compat64` | static | The standard CBLAS and LAPACKE names, with 32-bit or 64-bit integers ([Linking the standard names](CONSUMING.md#linking-the-standard-names)) |
| `BLASius::override` | shared | The standard names as weak forwarders. Exists for a shared `libblasius` |
| `BLASius::fortran`, `BLASius::fortran64` | static | The plain Fortran names (`dgemm_`), with 32-bit or 64-bit integers ([Calling from Fortran](API_FORTRAN.md#calling-from-fortran)) |
| `BLASius::static_<preset>_<width>` | interface | The registration object for a statically linked provider, e.g. `BLASius::static_openblas_lp64` ([STATIC_LINKING.md](STATIC_LINKING.md)). Not on macOS |

`libblasius` exports only names that start with `blasius_`.

## How the Shipped baseline is delivered

`BLASIUS_BASELINE_LINK` picks how the Shipped baseline (OpenBLAS, renamed per
width; [ADR 0006](adr/0006-shipped-baseline-built-from-source-with-rename-and-localize.md)) reaches the program:

| libblasius | `BLASIUS_BASELINE_LINK` | Result |
|---|---|---|
| shared | `shared` (default) | `libblasius_openblas_lp64` and `libblasius_openblas_ilp64` in `<libdir>/blasius/`, opened on first use, found through `libblasius`'s own location |
| shared | `embedded` | one self-contained `libblasius.so`: no baseline file, no `DT_NEEDED` on one, and only `blasius_` names exported (none of the baseline's) |
| static | `embedded` (default) | `libblasius.a` carries the baseline, so the Consumer's binary is self-contained |
| either | `none` | no Shipped baseline: a provider must be named |
| static | `shared` | a configure error, unless `BLASIUS_BASELINE_DIR` names the baseline files |

`embedded` builds the baseline from source. It cannot use a prebuilt `BLASIUS_BASELINE_DIR`,
which holds shared libraries. The Consumer needs no linker flag for it, also through an
intermediate static library. Default search and Gaps reach it exactly as they reach the `shared`
one. `blasius_get_slot_info` reports `BLASIUS_BINDING_STATIC_LINK`, the name `shipped-baseline`,
and as its library the module that holds `libblasius`.
Inside, each width is one object: the renamed OpenBLAS merged with its [registration
object](STATIC_LINKING.md), with every baseline symbol local.

**Idle threads at load.** OpenBLAS starts its thread pool when it is loaded. An embedded
baseline is in the binary from the start, so both widths start their pools before any BLAS call:

- By default each width starts one thread fewer than the number of CPUs, with a cap of 64 threads
  per width. With 16 CPUs that is 30 idle threads.
- They cost virtual memory (several GB mapped for both widths) and a few MB resident, not CPU time.
- `OPENBLAS_NUM_THREADS` (or `OMP_NUM_THREADS`), set before the program starts, caps both pools.
  `blasius_set_num_threads` changes how many threads run a call, not how many were started.

With `shared`, a pool starts only when its width's baseline is first opened.

## Running the tests

The tests also download Catch2:

```sh
cmake -B build -DBLASIUS_TESTS=ON
cmake --build build -j8
ctest --test-dir build --output-on-failure
```

They need no BLAS on the machine: they run against a small provider of their own, and those that
need a library which isn't installed report Skipped. [DEVELOPMENT.md](DEVELOPMENT.md) has the
presets, and [every library a full run uses](DEVELOPMENT.md#running-every-test).
