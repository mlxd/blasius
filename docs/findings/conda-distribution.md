<!-- SPDX-License-Identifier: Apache-2.0 -->
# Conda distribution for Consumers

## Question

Python packages with compiled extensions reach BLAS/LAPACK through two binding patterns ([Consumer call-shape patterns](consumer-call-patterns.md)): a **linked** Consumer, whose natively linked kernels library leaves CBLAS/LAPACKE names undefined for a wheel-provided library, and a **loaded** Consumer, which opens a wheel-provided library with `dlopen` and calls Fortran `?heev_` through `dlsym`. Does adopting BLASius require a conda package of it for either pattern? If one is ever wanted, what is the smallest conda-forge package that fits conda-forge's policy, what does conda-forge already provide for the Baseline provider, and how does conda-forge's BLAS switching interact with BLASius?

## System

- conda-forge linux-64 packages, downloaded and inspected statically: `libopenblas` 0.3.34 and `libopenblas-ilp64` 0.3.34 (pthreads builds), `openblas-ilp64` 0.3.34 (the development package), `libblas` and `libcblas` 3.11.0 (OpenBLAS variant), and `numpy` 2.5.4 for Python 3.14. Read with `readelf`, `nm` and `bsdtar`; nothing downloaded was executed.
- The anaconda.org and PyPI JSON APIs, the GitHub API for feedstocks, and conda-forge's maintainer documentation, CFEP-18, and the `blas` and `openblas` feedstock recipes.

## Method

- **Consumer packaging.** For two Consumers, one of each pattern: their presence and latest versions on conda-forge and PyPI, their feedstock recipes, open pull requests and CI status, and how their build and run time locate a wheel-provided BLAS. Also the presence of `scipy-openblas32` on conda-forge.
- **Policy.** Read conda-forge's rules on dependencies, vendored code, compiled objects, network access during builds and static linkage.
- **BLAS switching.** Read the `blas` feedstock's install scripts and build configuration, and listed which files the `libblas` and `libcblas` packages install as symlinks.
- **OpenBLAS packages.** For `libopenblas.so.0` and `libopenblas64_.so.0`: SONAME, `DT_NEEDED`, the defined dynamic symbols, a set of API and helper names in both manglings, the ILP64 names without the `64_` suffix and how many of those the LP64 library also defines, and the ILP64 library's `JUMP_SLOT` and `GLOB_DAT` relocations against such shared names. Also the static archives in the development package, and the BLAS `DT_NEEDED` of NumPy's `_multiarray_umath` and `_umath_linalg`.

## Results

### Consumers and conda today

| Pattern | On conda-forge | How it finds BLAS |
|---|---|---|
| linked | **no package**, no feedstock and no recipe pull request | `importlib.util.find_spec("scipy_openblas32")` plus a glob; fails with a request to install it through pip |
| loaded | packages exist but stopped updating more than two years earlier, before the release that added a runtime dependency on the `scipy-openblas32` wheel; update pull requests sit unmerged and the latest fail CI on every platform | its CMake hard-codes `$ORIGIN/../scipy_openblas32/lib`, with a note that this does not support conda; building without that path leaves `?heev_` aborting |

`scipy-openblas32` itself is not on conda-forge. So both patterns already rely on a pip wheel inside a conda environment, and would rely on a `blasius` wheel the same way.

### conda-forge policy

| Topic | Rule |
|---|---|
| Dependencies | every dependency must itself be a conda-forge package |
| Vendored code | package it separately (preferred when needed at run time), or allow it with its licence files (usually acceptable for build-time code only) |
| Compiled objects | built from source in conda-forge CI; binary repackaging needs explicit approval |
| Network during build | v1 (`recipe.yaml`) builds have no internet access |
| Static linkage | CFEP-18 prefers packages that work without static linkage between packages; static archives go in `-static` outputs |

So a feedstock cannot fetch OpenBLAS at build time; it must list it as a second source with its SHA-256, or not build it. Building the Shipped baseline would vendor a runtime dependency conda-forge already packages, against the preferred rule, and would add a second private OpenBLAS thread pool, which conda's `blas` metapackage exists to avoid. Renaming conda's own static archive (`openblas-ilp64` ships `lib/libopenblas64_.a`) is static linkage between packages.

### conda-forge BLAS switching

- Recipes build against the netlib `libblas`, `libcblas`, `liblapack` and `liblapacke`, so binaries record `DT_NEEDED libcblas.so.3` and friends. Each implementation variant installs those names as symlinks: measured, `libblas.so.3 -> libopenblasp-r0.3.34.so`. Users switch with `conda install "libblas=*=*mkl"` (or `openblas`, `blis`, `accelerate`, `newaccelerate`, `netlib`).
- **LP64 only:** no ILP64 `libblas` exists.
- The MKL variant's activation script exports `MKL_INTERFACE_LAYER=LP64,GNU` in every activated environment.
- conda-forge NumPy 2.5.4 links `libcblas.so.3`, `libblas.so.3` and `liblapack.so.3`.

### conda-forge OpenBLAS for a Baseline provider

| | LP64 | ILP64 |
|---|---|---|
| Run package | `libopenblas` | `libopenblas-ilp64` |
| Platforms | linux-64, aarch64, ppc64le, riscv64; osx-64, arm64; win-64, arm64 | the same minus Windows |
| File and SONAME (Linux) | `libopenblas.so.0` | `libopenblas64_.so.0` |
| Mangling | plain | `64_` suffix (`cblas_dgemm64_`, `dgemm_64_`, `LAPACKE_dgesv64_`, `openblas_set_num_threads64_`) |
| Build | `DYNAMIC_ARCH=1 USE_THREAD=1 NUM_THREADS=128 NO_AFFINITY=1`, Fortran LAPACK on `libgfortran.so.5`, `pthreads` and `openmp` variants | the same plus `INTERFACE64=1 SYMBOLSUFFIX=64_` |
| Dynamic symbols | 18,343 | 18,343, of which **13,206 unsuffixed**, all also defined by the LP64 library |

- The ILP64 library has **745 interposable relocations** (`JUMP_SLOT`, `GLOB_DAT`) against names the LP64 library also defines, among them `dlarf1f_` (`R_X86_64_GLOB_DAT`), which its `dgeqr2_64_` calls.
- The bare `libopenblas64_.so` link name ships only in the development package; macOS names are `libopenblas.0.dylib` and `libopenblas64_.0.dylib`.
- LAPACK coverage matches the Shipped baseline's: `dlatms_` present; `dgesvxx_`, `dlaghe_` and `dla_gerfsx_extended_` absent in both widths.

### Interactions with BLASius (reasoned, not run)

1. **Two independent switches.** conda's switch is an install-time symlink that reaches only what links `lib*.so.3`; BLASius's provider choice is run-time configuration. A `blasius` package should not put `libblas` in `host`: libblasius links no BLAS, and `libblas`'s `run_exports` would add a meaningless dependency.
2. **A shared instance.** A provider named `libopenblas.so.0`, opened after NumPy loaded `libcblas.so.3 -> libopenblasp-r0.3.34.so`, matches the loaded SONAME, so glibc returns the same instance: one thread pool, but BLASius's thread settings then change NumPy's BLAS too, and a Swap away does not unload it.
3. **Following conda's switch is lossy.** `libcblas.so.3` is whatever the user switched to (MKL's `libmkl_rt.so` included), so a fixed label and thread-control family for it are wrong; with `blis` or `netlib`, CBLAS and LAPACKE are different files. Following the switch properly needs run-time identification (`openblas_get_config`, `mkl_get_version`, `bli_info_get_version_str`) and providers spanning several libraries.
4. **MKL under conda.** With `MKL_INTERFACE_LAYER=LP64,GNU` set, an unmangled MKL ILP64 candidate gets LP64 behaviour; only MKL's `_64`-suffixed names are safe there.
5. **pip and conda `blasius` in one environment** give two libblasius instances, which BLASius's per-process instance check reports.

## Conclusion

No conda package is needed for either binding pattern to adopt BLASius: the linked pattern has no conda package, and the loaded pattern's conda packages already stalled on its dependency on a wheel-only library, so conda users install both with pip today and would install a `blasius` wheel the same way. If a feedstock is ever wanted, the minimal one is a v1, offline recipe that builds the release sdist with `pip install . --no-deps --no-build-isolation` and `BLASIUS_BASELINE_LINK=none`, keeps the wheel's site-packages layout, takes `libopenblas` and `libopenblas-ilp64` as run dependencies (no ILP64 on Windows), does not take `libblas`, and names `libopenblas.so.0` (plain) and `libopenblas64_.so.0` (`64_`) as the Baseline provider per width through a packager default. That needs three things from BLASius: a packager-level `baseline` default for `none` builds, conda's runtime ILP64 SONAME and macOS `.0.dylib` names among the `64_`-suffixed Default search candidates, and a documented statement that a `none` build's isolation rests on targeted rebinding plus the OpenBLAS init hook, and that it shares its OpenBLAS instance with NumPy. What a `none` build gives up against the Shipped baseline is rename-and-localize isolation (conda's ILP64 library leaves 13,206 internal names unsuffixed and interposable), a private instance, control of the LAPACK flavour and build flags, and the user's choice of threading model.

## Limits

- **Nothing was run in a conda environment**, and no feedstock was built.
- **Not run:** BLASius's Default search against conda's libraries, SONAME sharing with NumPy's instance, `dlopen` through conda's `$ORIGIN` rpaths, and conda's ILP64 library next to its LP64 library in global scope. The capture hazard rests on the static symbol and relocation counts here and on the measurements in [Provider symbol isolation in one process](provider-isolation.md) for other OpenBLAS builds.
- The LP64 development package's static archive was assumed from the shared recipe glob, not inspected.
- macOS conda packages were not inspected.

## Used by

- [ADR 0005: C-only ABI with a header-only C++ wrapper](../adr/0005-c-only-abi-with-header-only-cpp-wrapper.md), for leaving a conda package out of the package forms
- [ADR 0006: Shipped baseline built from source through a rename-and-localize pipeline](../adr/0006-shipped-baseline-built-from-source-with-rename-and-localize.md), for what a build without the Shipped baseline gives up
- [Usage: how the Shipped baseline is delivered](../BUILDING.md#how-the-shipped-baseline-is-delivered), for the `none` delivery mode
