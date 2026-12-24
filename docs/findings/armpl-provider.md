<!-- SPDX-License-Identifier: Apache-2.0 -->
# ArmPL as a provider

## Question

What do Arm Performance Libraries (ArmPL) expose as a provider on Linux aarch64 and macOS arm64? Which files carry which integer width and threading, under which names, what do they need from the process at load time, how are threads controlled, where does each install route put the libraries, and do the licence terms allow ArmPL as a shipped baseline?

## System

- ArmPL 26.07.0: Arm's Linux arm64 `.deb` (`arm-performance-libraries_26.07.0-1530_arm64.deb`, SHA-256 matching Arm's apt index) and Arm's macOS package (`armpl_26.07_flang-22.dmg` inside the `.tgz`).
- Inspected on a Linux host with GNU binutils and LLVM tools. No aarch64 or Apple hardware; nothing from the packages was executed.

## Method

- Unpacked both packages and read their file layout, `pkg-config` files, modulefile, release notes, README and EULA.
- Read the ELF dynamic metadata of every `libarmpl_*.so` with `readelf -d` and `nm -D` (SONAME, `DT_NEEDED`, RPATH, defined and undefined symbols, symbol versions), and the Mach-O load commands of every `.dylib` with `llvm-objdump --macho --dylibs-used --rpaths` and `nm`.
- Counted exported `cblas_*` and `LAPACKE_*` names per library, and searched the exports for thread-count functions.
- Read Arm's apt and rpm repository indexes, Arm's install guide, the Spack `armpl-gcc` recipe and the Homebrew cask for install routes and environment.
- No disassembly: the EULA forbids it. Arm's online reference guide could not be fetched as text, so facts come from the shipped artefacts.

## Results

### Variants and names

| File | Width | Threading | Linux | macOS |
|---|---|---|---|---|
| `libarmpl_lp64` | LP64 | serial | `.so`, `.a` | `.dylib`, `.a` |
| `libarmpl_lp64_mp` | LP64 | OpenMP | `.so`, `.a` | `.dylib`, `.a` |
| `libarmpl_ilp64` | ILP64 | serial | `.so`, `.a` | `.dylib`, `.a` |
| `libarmpl_ilp64_mp` | ILP64 | OpenMP | `.so`, `.a` | `.dylib`, `.a` |

- Compatibility symlinks: `libarmpl` → `lp64`, `libarmpl_mp` → `lp64_mp`, `libarmpl_int64[_mp]` → `ilp64[_mp]`. Each real file also has `.so.3` and `.so.3.12.1` symlinks (the LAPACK version).
- **Plain spec names in both widths:** `cblas_dgemm`, `LAPACKE_dgesv`, `LAPACKE_dgesv_work`, `dgemm_`, with no prefix and no suffix. Every Linux shared library exports 202 `cblas_*` and 2597 `LAPACKE_*` names, LP64 and ILP64 alike; the macOS ILP64 dylib exports `_cblas_dgemm` too. The width is chosen by which file is loaded.
- Headers ship under standard names (`cblas.h`, `lapacke.h`, `lapack.h`) and under `armpl_*` names. `armpl_int_t` (and `lapack_int`) is `int64_t` when `INTEGER64` is defined; the ILP64 `pkg-config` files add `-DINTEGER64`.
- Extras: `cblas_?gemm_batch`, `cblas_?gemmt`, BF16 BLAS (new in 26.07), `?IMATADD`/`?OMATADD`, sparse, an FFTW3 interface, OpenRNG and `libamath`.

### What each file needs from the process

| | Linux ELF | macOS Mach-O |
|---|---|---|
| Identity | **no `DT_SONAME`**; `RPATH=$ORIGIN` | install name `@rpath/libarmpl_<variant>.dylib` |
| Dependencies | `libc.so.6`, `libm.so.6` only; Fortran and C++ runtimes linked in privately under `_armpl_internal_*` names | `libSystem`, `libc++`; `_mp` also `@rpath/libomp.dylib` |
| `_mp` OpenMP | undefined, unversioned `GOMP_*` and `omp_*` symbols, **but no `DT_NEEDED` on `libgomp.so.1`**; Arm's `armpl-*-omp.pc` adds `-fopenmp` | LLVM `libomp` (`__kmpc_*`); a `libomp.dylib` ships in the same `lib/`, but `LC_RPATH` has no `@loader_path` (it lists `@executable_path/../lib`, `/usr/local/lib`, Homebrew Cellar paths and a build-machine path); Arm says to set `DYLD_LIBRARY_PATH` |
| Static C link | — | needs the bundled `libflang_rt.runtime.a` and `-lc++` |

The serial libraries have no OpenMP references. macOS builds are LLVM clang and flang only (`flang-22` in 26.07).

### Threads

ArmPL has no thread-count API of its own: no `armpl_set_num_threads` is exported, and the only `*max_threads` symbols are internal C++. The `_mp` variants are controlled through `omp_set_num_threads` and `OMP_NUM_THREADS`. The binaries contain undocumented `ARMPL_*` environment-variable strings (`ARMPL_TARGET`, `ARMPL_THREAD_THROTTLE`). 26.07 adds `armpl_set_reproducibility()`.

### Install routes

| Route | Library directory | Environment |
|---|---|---|
| Linux apt or rpm package | `/opt/arm/arm-performance-libraries/lib` (unversioned) | none until the module is loaded |
| Linux tarball installer (`--accept`, `--install-to`) | `/opt/arm/armpl_<ver>_gcc/lib` | none until the module is loaded |
| Environment module | — | `ARMPL_DIR` (appended, so it can hold a list), `ARMPL_LIBRARIES`, `ARMPL_INCLUDES`, `LD_LIBRARY_PATH`, `PKG_CONFIG_PATH`, `BLAS`/`LAPACK` → `libarmpl_lp64` |
| macOS `.dmg` installer or Homebrew cask | `/opt/arm/armpl_26.07_flang-22/lib` | `armpl_env_vars.sh` sets `ARMPL_DIR`, `ARMPL_LIBRARIES`, `ARMPL_INCLUDES` |

- Nothing goes on a default loader path or into `ld.so.conf`, and with no SONAME a bare-name `dlopen("libarmpl_lp64.so")` works only when `LD_LIBRARY_PATH` covers the directory.
- No official PyPI or conda-forge package exists. Spack's `armpl-gcc` is marked not redistributable.
- Every route is non-interactive: `apt-get install -y arm-performance-libraries` after Arm's repository package (522 MB download, about 2.35 GB installed, no EULA prompt), the tarball installer with `--accept`, or the macOS installer script with `-y`.

### Licence

ArmPL is free with no licence key, under Arm's "Simplified End User License Agreement for Free of Charge Arm Redistributables". Redistribution is allowed only in object code inside software with "substantial additional functionality", recipients must be bound by the EULA, and reverse engineering and disassembly are banned.

## Conclusion

ArmPL fits the plain-name preset shape: no prefix, no suffix, the width set by the file loaded. The serial variants are self-contained. The Linux `_mp` variants need a GNU-ABI OpenMP runtime already in global scope, which the provider loader has to preload, and thread control for them has to resolve `omp_set_num_threads` against that runtime, because a lookup through the provider's handle cannot find a runtime missing from its `DT_NEEDED` chain. On macOS, `_mp` cannot find its bundled `libomp` from an absolute-path load unless that `libomp.dylib` is loaded first. With no SONAME and no loader registration, discovery has to probe, in order: `$ARMPL_LIBRARIES`, `$ARMPL_DIR/lib`, `/opt/arm/arm-performance-libraries/lib`, the highest `/opt/arm/armpl_*/lib`, then the bare name. The EULA's flow-down terms make ArmPL a user-installed, opt-in provider, not a baseline candidate.

## Limits

- **Nothing was run here.** The load-time and thread-control consequences are inferred from metadata. The [targeted rebinding gates finding](rebinding-gates.md) later loaded all four Linux variants under `qemu-aarch64-static` (with `libgomp` global first for `_mp`); no row has run on aarch64 hardware. That run also showed that both widths cannot share one process: the names are identical, and ArmPL's constructors bind to the other width's copy before rebinding can act, ending in a double free at exit.
- **macOS `_mp`:** not run here. The [macOS arm64 smoke test](macos-arm64-smoke.md) later showed that loading `<armpl>/lib/libomp.dylib` by absolute path first satisfies the `@rpath/libomp.dylib` reference, and `_mp` then runs threaded.
- Whether the Linux `_mp` libraries work on LLVM `libomp` through its `GOMP_*` entry points is unverified; the unversioned symbols suggest they do.
- The module name and versioned directory of the 26.07 Linux tarball install disagree between Arm's release notes (`armpl_26.07.0_gcc`) and install guide (`armpl/26.07_gcc`).
- The macOS README lists Monterey, Ventura and Sonoma as supported, which looks stale.

## Used by

- [ADR 0007: default search is baseline-first, and `auto` is an opt-in](../adr/0007-default-search-is-baseline-first-with-auto-opt-in.md), for the `armpl` preset, its discovery order and the `_mp` default
- [ADR 0001: targeted rebinding for provider isolation](../adr/0001-targeted-rebinding-for-provider-isolation.md), for the refusal of ArmPL's two widths together
- [Providers: finding a provider word's library](../PROVIDERS.md#12-finding-a-provider-words-library), for the OpenMP preload before `_mp`
