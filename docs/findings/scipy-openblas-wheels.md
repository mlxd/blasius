<!-- SPDX-License-Identifier: Apache-2.0 -->
# scipy-openblas wheel contents and redistribution

## Question

What do the `scipy-openblas32` and `scipy-openblas64` wheels on PyPI contain on each platform: shared or static libraries, headers, and under which symbol names? Does their mangling match BLASius's presets, and what escapes it? How are they versioned, how do NumPy and SciPy consume them, and what do upstream policy and the licences allow: a runtime dependency, CI use, or vendoring?

## System

- `scipy-openblas32` and `scipy-openblas64` 0.3.34.237.0, the Linux x86_64 and aarch64 (`manylinux_2_27`/`2_28`), macOS arm64 (`macosx_11_0`) and, for contrast, `win_amd64` wheels, each verified against its PyPI SHA-256.
- Inspected on Linux with `readelf`, `nm`, `llvm-otool` and `llvm-ar`. Installed NumPy 2.5.1 and SciPy 1.18.0 wheels for their vendored copies.
- Upstream sources: the `MacPython/openblas-libs` build scripts at `2b6df42`, NumPy at `db8bac3`, SciPy at `d1d4a8a`, and the PyPI JSON API for release history.

## Method

- Unpacked each wheel and listed its files.
- Per library: SONAME or install name, `DT_NEEDED` or load commands, RPATH, the glibc symbol-version ceiling, and the defined dynamic symbols. Counted the exports that carry no `scipy_` prefix (and, for the 64 library, no `64_` suffix), and their visibility.
- Read `readelf -r` for `JUMP_SLOT`, `GLOB_DAT` and `ABS64` relocations against those unprefixed names, to see which the library calls through interposable slots.
- Read the shipped headers, `.pc` file and CMake config for the names and integer types they declare.
- Read the upstream build scripts, README, helper module and the NumPy and SciPy wheel-build and meson code; read `readelf -d` on the NumPy and SciPy extension modules and their vendored libraries.
- Read the licence files shipped in the wheels.

## Results

### Contents

| Platform | Library (32 / 64) | Bundled runtime | Linkage |
|---|---|---|---|
| Linux x86_64 | `lib/libscipy_openblas.so` / `lib/libscipy_openblas64_.so` (about 24 MB) | hashed `libgfortran.so.5` and `libquadmath.so.0` in `lib/` | SONAME = file name, `RPATH=$ORIGIN`, glibc 2.27 or older |
| Linux aarch64 | the same names (about 26 MB) | hashed `libgfortran.so.5` only | the same |
| macOS arm64 | `lib/libscipy_openblas.dylib` / `lib/libscipy_openblas64_.dylib` (about 14 MB) | `libgfortran`, `libquadmath`, `libgcc_s` in `.dylibs/` | install name `@rpath/…`, gfortran through `@loader_path/../.dylibs/` |
| Windows amd64 | `.dll` plus a `.lib` import library | none | — |

- **Shared libraries only.** The build deletes the static archives on purpose; a renamed static library exists only in a CI by-product tarball, not a distribution channel.
- Headers (`cblas.h`, `lapacke.h`, `lapack.h`, …), `lib/pkgconfig/scipy-openblas.pc` and `lib/cmake/openblas/OpenBLASConfig.cmake` ship too. The headers are pre-mangled: `scipy_cblas_dgemm64_`, `scipy_LAPACKE_dgesv64_`.
- **Header pitfall:** the 64 wheel's `lapacke.h` makes `lapack_int` 64-bit only under `LAPACK_ILP64`, and the shipped `.pc` Cflags do not define it.
- Build flags: `DYNAMIC_ARCH=1 USE_OPENMP=0 NUM_THREADS=64`, `-fvisibility=protected`, `SYMBOLPREFIX=scipy_`, plus `INTERFACE64=1 SYMBOLSUFFIX=64_` for the 64 build. The threading is **pthreads**, capped at 64 threads (24 on Windows).

### Mangling

| Surface | scipy-openblas32 | scipy-openblas64 |
|---|---|---|
| CBLAS | `scipy_cblas_dgemm` | `scipy_cblas_dgemm64_` |
| LAPACKE | `scipy_LAPACKE_dgesv` | `scipy_LAPACKE_dgesv64_` |
| Fortran BLAS/LAPACK | `scipy_dgemm_` | `scipy_dgemm_64_` |
| Control | `scipy_openblas_set_num_threads` | `scipy_openblas_set_num_threads64_` |

This matches the presets (prefix `scipy_`, suffix `64_` after the C name, `_64_` for Fortran names).

| Platform | Exports | Without the prefix (and suffix) |
|---|---|---|
| Linux x86_64, both widths | 5226 | **78**, the same list in both |
| Linux aarch64, both widths | 14181 | **9088** |
| macOS arm64 | 5097 | 4 (`openblas_cancel*`, `___emutls_*`) |

- The 78 on x86_64 include the strided batch GEMM (`cblas_?gemm_batch_strided`, `?gemm_batch_`), `openblas_cancel`, `openblas_setaffinity` and `openblas_getaffinity`, LAPACK 3.12 helpers (`?laqz0_`…`?laqz4_`, `?larf1f_`, `?larf1l_`, `?larft_lvl2_`, `?roundup_lwork_`) and extended-precision routines. They carry the same names in both widths.
- On aarch64 the extra unprefixed names are `DYNAMIC_ARCH` internals: per-core kernels, the `gotoblas*` tables and driver routines. Most are `PROTECTED`; the assembly kernels are `DEFAULT`.
- **Interposable:** the unprefixed LAPACK helpers have `DEFAULT` visibility and are called through `JUMP_SLOT` relocations (`dlarf1f_`, `dlaqz0_`, `sroundup_lwork_` in the 64 library; 35 such imports in the 32 library). On aarch64, `ABS64` relocations in the `gotoblas_*` tables point at `DEFAULT` kernels. Any earlier global definition of those names, including the other width's scipy-openblas, captures them.
- The wheel's own Python module loads its library with `ctypes.RTLD_GLOBAL` on import.

### Versions and consumers

- The version is `<OpenBLAS release>.<commits since the tag>.<rebuild>`: `0.3.34.237.0` is OpenBLAS `v0.3.34-237-g1ad90fb1`, a `develop` snapshot. 25 releases of `scipy-openblas32` appeared in about 14 months, one of them yanked.
- NumPy and SciPy pin different exact versions (`==0.3.34.106.0` and `==0.3.34.237.0`); installed NumPy 2.5.1 vendors 0.3.33.112.0.
- Both build against the wheel through `pkg-config` and meson. NumPy wheels use scipy-openblas64 (Accelerate on macOS arm64 from 14); SciPy wheels use scipy-openblas32.
- At run time neither depends on the package. auditwheel or delocate copies the library into `numpy.libs/` or `scipy.libs/` under a hash-suffixed SONAME (`libscipy_openblas64_-017048f4.so`, `libscipy_openblas-5f890258.so`), reached through the extensions' `DT_NEEDED`.
- The helper module offers `get_include_dir()`, `get_lib_dir()`, `get_library()` and `get_pkg_config()`, with no backwards-compatibility guarantee. Both packages register the same `pkg-config` name, `scipy-openblas`.

### Policy and licences

| Component | Licence |
|---|---|
| Wheel packaging and helper | BSD-2-Clause |
| OpenBLAS, and the LAPACK built into it | BSD-3-Clause |
| Bundled `libgfortran` | GPL-3.0-or-later with the GCC Runtime Library Exception 3.1 |
| Bundled `libquadmath` (Linux x86_64, macOS) | LGPL-2.1-or-later |

Upstream's README asks projects other than NumPy and SciPy not to add a runtime dependency on these wheels ("likely to lead to breakage or symbol conflicts"); build-time and CI use and vendoring are allowed with `==` pins. Upstream intends to stop shipping `libgfortran` and drop `libquadmath` (`openblas-libs#281`).

## Conclusion

scipy-openblas is a provider to discover at run time and to pin with `==` for CI and tests, not a runtime `Requires-Dist`. The presets' mangling is correct for CBLAS, LAPACKE, Fortran names and thread control; the strided batch GEMM and the cancellation API escape the rename and share one name across widths, so name-based dispatch could not tell the widths apart for them. A bare-SONAME probe rarely finds the library: the wheel's `lib/` is on no loader path and the NumPy and SciPy copies have hashed names, so discovery needs an absolute path, which works because `RPATH=$ORIGIN` finds the bundled runtime. The unprefixed, interposable LAPACK helpers mean a global LAPACK of 3.12 or later, or the other width's scipy-openblas, can capture the library's internal calls. There is no static archive to embed, so a static or renamed OpenBLAS has to be built from source. Vendoring the binaries brings the BSD notices plus the obligations of the bundled `libgfortran` (GPL with a runtime exception) and `libquadmath` (LGPL, no exception).

## Limits

- **Static inspection only.** The capture of the unprefixed helpers by a global definition is inferred from relocations and visibility here; the [provider isolation finding](provider-isolation.md) measured the cross-width capture.
- No open upstream issue was found for the 78 escaping names.
- The licence reading is not legal advice.
- The NumPy-vendored 0.3.33 build has a different export set from the 0.3.34.237.0 wheel inspected here.
- The musllinux, ppc64le, s390x, riscv64, macOS x86_64 and Windows ARM wheels were not inspected.

## Used by

- [ADR 0006: Shipped baseline built from source through a rename-and-localize pipeline](../adr/0006-shipped-baseline-built-from-source-with-rename-and-localize.md), for not depending on or repackaging scipy-openblas
- [ADR 0007: default search is baseline-first, and `auto` is an opt-in](../adr/0007-default-search-is-baseline-first-with-auto-opt-in.md), for the `scipy-openblas` preset
- [Providers: licence facts](../PROVIDERS.md#41-licence-facts), for the per-platform exclusion that follows from the bundled `libquadmath`
