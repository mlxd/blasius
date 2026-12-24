<!-- SPDX-License-Identifier: Apache-2.0 -->
# Consumer stand-ins

This page is for contributors who change what a Consumer sees: the exported names, the package, the
wheel or the load path. To run these tests, go to [The two routes](#the-two-routes).

`tests/consumers/` holds two test-only **Consumers** that use an installed
BLASius through the two binding patterns that Python packages with compiled
extensions use for a wheel-provided BLAS/LAPACK today. They show that each
pattern's call shapes, binding mode and results work against the real package,
through the route that pattern takes. No Consumer's code is copied or vendored.
The patterns are summarised in the finding
[Consumer call-shape patterns](findings/consumer-call-patterns.md), and the contract the stand-ins bind
to comes from ADR 0002 (prefixed exports), ADR 0010 (the `?heev` target), the
`-lblasius` linker name and the `blasius_` symbol prefix.

## What each stand-in copies

### `linked`: own prototypes, bound at link time

| Pattern | Stand-in |
|---|---|
| A kernels library that links **no BLAS** and leaves `scipy_cblas_*`/`scipy_LAPACKE_*` symbols undefined | `linked/kernels.cpp`: links no BLAS on the wheel route and leaves 52 undefined `blasius_*` names (the 44 routines below plus 8 Q-builders the oracle needs) |
| Its own prototypes, the CBLAS/LAPACKE enum values copied in, `lapack_int` = `int`; no `cblas.h` or `lapacke.h` | The same. `linked/kernels.hpp` declares the prototypes under one prefix macro, `CONSUMER_SYMBOL_PREFIX`: `scipy_` against scipy-openblas, `blasius_` against BLASius |
| 4 CBLAS (`cblas_?trsm`) and 40 high-level LAPACKE routines: `{s,d,c,z}` × `getrf`, `geqrf`, `orgqr`/`ungqr`, `potrf`, `gesdd`, `syevd`/`heevd`, `geev`, `gees`, `gehrd`, `sytrd`/`hetrd`. Both layouts, LP64 | All 44, each run in `LAPACK_ROW_MAJOR` and `LAPACK_COL_MAJOR` |
| A JIT compiler links each generated program with `-L<dir> -Wl,-rpath,<dir> -l<scipy_openblas> -l<kernels>`, `--disable-new-dtags` (DT_RPATH, so dependencies inherit it) and `--no-as-needed` | `wheel_route.py setup` links the program library with `-L<blasius.get_lib_dir()> -Wl,-rpath,<same> -lblasius -lconsumer_kernels` and the same two flags; `-lblasius` goes through the wheel's linker-name shim |
| The program is loaded with `ctypes.CDLL` (`RTLD_LOCAL`) | The same |
| macOS arm64: Accelerate through a bundled LAPACKE shim | A Consumer default, `blasius.default_provider(blasius.dense_lp64, name="accelerate")`; tested on an Intel Mac |

### `loaded`: `dlopen` and `dlsym` at run time

| Pattern | Stand-in |
|---|---|
| A loader singleton: one process-wide `dlopen`, `RTLD_LAZY \| RTLD_NODELETE` (local scope), of a baked path, or of the bare file name through the object's own rpath | `loaded/loader.cpp`: the same singleton. Given a path (from `blasius.get_library()`) it opens that path. Given none, it opens the bare SONAME, which resolves through its RUNPATH `$ORIGIN/../blasius/lib` |
| `dlsym` of `scipy_cheev_` and `scipy_zheev_` (Fortran) to diagonalise a Hermitian matrix: the row-major input transposed by hand, a workspace query (`lwork = -1`), then `jobz='V'`, `uplo='L'` | `dlsym` of `blasius_LAPACKE_cheev_work` and `blasius_LAPACKE_zheev_work` (the ADR 0010 target), with the same call shape in `LAPACK_COL_MAJOR` |
| An opt-in BLAS build, off in every shipped wheel: `cblas_{c,z}dotc_sub` and `cblas_{c,z}axpy` under stock names, `size_t` into `int` | `loaded/blas_path.cpp`: the same four routines under stock names, linked through `BLASius::compat` (CMake route) |

## The oracle

`common/oracle.hpp` is plain C++ and never calls BLAS, so a wrong provider
can't vouch for itself. Each routine gets residual and identity checks scaled
by `n·eps·‖A‖` (the bound is 30, the same as LAPACK's own test suite):

- `trsm`: `op(A)·X = α·B`
- `getrf`: `P·L·U = A`
- `geqrf` + `orgqr`/`ungqr`: `Q·R = A`, `QᴴQ = I`
- `potrf`: `L·Lᴴ = A`
- `gesdd`: `U·Σ·Vᴴ = A`, with orthonormal factors and descending, non-negative σ
- `syevd`/`heevd` and `?heev_work`: `A·V = V·Λ`, ascending Λ, unitary V
- `geev`: `A·v = λ·v` for each eigenpair
- `gees`: `Q·T·Qᴴ = A`, unitary Q, T (quasi-)upper triangular
- `gehrd`, `sytrd`/`hetrd`: Q rebuilt with `?orghr`/`?unghr` and
  `?orgtr`/`?ungtr` (through BLASius too), then `Q·H·Qᴴ = A` with H Hessenberg
  or tridiagonal

The same inputs run in both layouts must agree on their invariant quantities
(solutions, factors, eigenvalues and singular values). Every buffer has a
padded leading dimension, so a provider that ignores `lda` is caught.

The **optional comparison** calls an independent LP64 provider directly
(`BLASIUS_CONSUMER_COMPARE_LIB`, default system OpenBLAS
`/usr/lib/libopenblas.so.0`) and compares the same invariants within
tolerance, never bit for bit. For `linked` it uses the provider's plain
`cblas_`/`LAPACKE_` names. For `loaded` it uses Fortran `cheev_`/`zheev_`,
which is what the pattern calls before it moves to BLASius. If the provider is
absent, the comparison is skipped cleanly. scipy-openblas32 isn't wired in: it
may only be used when the
[`BLASIUS_LGPL_DEPS`](LICENSING.md#blasius_lgpl_deps) policy isn't `refuse`.

## The two routes

Neither route includes from, or links to, the BLASius build or source tree.
`consumers_check.cmake` checks this on every compile and link line.

- **CMake route** (label `consumer`, in the `default` preset). The fixture
  `consumers.install` installs the build into a temporary prefix. Then
  `consumers.linked_cmake` and `consumers.loaded_cmake` configure the
  out-of-tree projects `tests/consumers/{linked,loaded}` with
  `find_package(BLASius)` and that prefix, build them and run them. In this
  route the kernels link `BLASius::blasius`. The stand-ins are compiled with
  the main build's flags, so under the `asan` and `tsan` presets they are
  sanitised too. Any UBSan report from a stand-in run fails the test, even
  one the sanitizer recovers from. Under Clang they are compiled with
  `-fno-sanitize=function`: their own declarations of the routines are sound,
  but their function type differs from libblasius's, and that check would
  report every call ([API_C.md](API_C.md#declaring-the-routines-yourself)).
- **Wheel route** (labels `python` and `consumer`, in the `python` preset).
  `python.consumers_setup` installs the wheel that `python.wheel_build` already
  built into a fresh venv of its own. It finds libblasius through
  `blasius.get_lib_dir()` and `blasius.get_library()`, the way both patterns
  find scipy-openblas32 today. Then:
  - `python.consumers_linked` runs `readelf` checks: the program has
    `DT_NEEDED` on the libblasius SONAME and `DT_RPATH`, with no `RUNPATH` and
    no `scipy_` or plain BLAS names. The kernels link no BLAS. It then runs the
    44 routines in both layouts through `ctypes.CDLL`.
  - `python.consumers_loaded` runs both `dlopen` forms.
  - `python.consumers_coexistence` loads both stand-ins and `blasius` into one
    process. `dladdr` on each stand-in's bound symbol gives the same
    libblasius, `/proc/self/maps` shows one mapping, and the duplicate-instance
    Warning doesn't fire.
  - `python.consumers_coexistence_numpy` runs the same process with numpy
    imported and used first, so its ILP64 `libscipy_openblas64_` is mapped. All
    84 results must be unchanged.

numpy is **optional**, like any other package, and is not in the pinned
tooling. Its x86_64 wheel bundles `libquadmath`, which is LGPL with no runtime
exception. The test borrows numpy from the tooling venv when that venv has it.
It reports Skipped, with the reason, in two cases: when numpy can't be imported
in the test venv, and when the build's `BLASIUS_LGPL_DEPS` is `refuse`.

```sh
taskset -c 0-7 ctest --test-dir build/default -L consumer            # CMake route
taskset -c 0-7 ctest --test-dir build/default -R 'python\.(wheel_build|consumers)'  # wheel route
```

On macOS there are two more (label `macos-release`). `python.consumers_macos_accelerate`
runs `linked` on Accelerate through a Consumer default. `python.consumers_macos_tbd` checks
`-lblasius` through the Mach-O `.tbd` shim. They pass on an Intel Mac.

## Not covered here

- **meson and pkg-config.** `tests/consumers/meson` has its own small projects, run as
  `consumers.meson.*` (label `consumer`).
- **ILP64.** Neither pattern uses it today.
- **Thread control.** See [CONFIGURATION.md](CONFIGURATION.md#thread-control).
