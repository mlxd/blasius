<!-- SPDX-License-Identifier: Apache-2.0 -->
# macOS arm64 smoke test of provider assumptions

## Question

Several of BLASius's provider assumptions for macOS arm64 rested on documentation and SDK stubs. Measured with standalone probes on GitHub-hosted macOS runners (BLASius itself was not built or run):

1. Can `dlsym` reach Accelerate's `$NEWLAPACK` and `$NEWLAPACK$ILP64` names from a `dlopen` of the framework, and do they compute correctly?
2. Does Accelerate export any `LAPACKE_*` symbol?
3. Does `BLASSetThreading` reach the legacy symbol family, and what is its scope?
4. Does `DYLD_INSERT_LIBRARIES` of a provider override a weak stub?
5. Which Python builds keep `DYLD_*` variables, how are they signed, and what are CPython's default `dlopen` flags?
6. Is the row-major in-place-transpose path bitwise identical to netlib LAPACKE's copy path when both run on Accelerate's `$NEWLAPACK` LAPACK, and how far do the copy-free tricks deviate there?
7. Does a `ctypes` preload by absolute path satisfy an extension module's dependency on `@rpath/libblasius.0.N.dylib` when the extension has no rpath, and does the preload stay out of global scope?
8. Do two-level namespaces keep an `RTLD_LOCAL` provider's own calls inside it?

Also: does ArmPL's threaded `_mp` library load by absolute path, OpenMP runtime included; where is Homebrew's OpenBLAS; and does the Shipped baseline's rename-and-localize pipeline work on Mach-O without GNU `objcopy`?

## System

- GitHub-hosted Actions runners, images `macos-15` and `macos-26`: virtual machines on Apple M1 hardware, 3 virtual cores, with System Integrity Protection (SIP) **disabled** (`csrutil status`). Run in November 2026. No physical Mac was used.
  - macOS 15.8.2 arm64, Xcode 16.4 (ld-1167.5);
  - macOS 26.7.2 arm64, Xcode 26.6 (ld-1267, Clang 21).
- Providers: Accelerate; Homebrew OpenBLAS 0.3.34; the scipy-openblas32 and scipy-openblas64 macOS arm64 wheels; ArmPL 26.07; OpenBLAS v0.3.34 built from source as static archives.
- Reference for item 6: netlib LAPACKE 3.12.1, compiled from source.
- Pythons: the Xcode command-line tools' `/usr/bin/python3` (3.9), Homebrew 3.13, python.org 3.14, a python.org framework build of 3.13, a python-build-standalone 3.13 (as installed by uv), and conda-forge (Miniforge) 3.14.
- The probes are standalone C, Python and shell, with no BLASius code; item 7 uses a stand-in `libblasius.0.1.dylib`.

## Method

1. **Accelerate names.** `dlopen("/System/Library/Frameworks/Accelerate.framework/Accelerate")`, then `dlsym` of `cblas_dgemm`, `cblas_dgemm$NEWLAPACK`, `cblas_dgemm$NEWLAPACK$ILP64`, `dgesv_`, `dgesv$NEWLAPACK` and `dgesv$NEWLAPACK$ILP64`, each called on a known problem and checked. `dyld_info -exports` on vecLib's `libBLAS.dylib` and `libLAPACK.dylib` in the shared cache, counting each family.
2. **LAPACKE.** Export counts of `LAPACKE` names in both dylibs, and `dlsym` of `LAPACKE_*` names in each family through the handle and through `RTLD_DEFAULT`. Also the `lsame` exports.
3. **Threading.** `dgemm` and `dgetrf` at n = 2000 in each family under `BLASSetThreading` SINGLE and MULTI, recording CPU time over wall time and the task's thread count; a new pthread reading `BLASGetThreading` after the main thread set SINGLE; the same with `VECLIB_MAXIMUM_THREADS=1`. Side check: the upper bits of the LP64 `cblas_idamax` return register.
4. **Weak stub against an inserted provider.** A `libstub.dylib` with a weak `cblas_ddot` returning a marker value, and three Consumers: one linking `libstub.dylib`, one with the stub compiled into the executable, and the same with `-export_dynamic`. Each ran alone and with `DYLD_INSERT_LIBRARIES` set to a strong-only `cblas_ddot`, to a strong `cblas_ddot` plus one unrelated dummy weak definition, and to an `__interpose` shim that links `libstub.dylib`. Header flags (`otool -hv`), the `cblas_ddot` fixups (`dyld_info -fixups`) and `DYLD_PRINT_BINDINGS` output were recorded.
5. **Pythons.** For each interpreter: `codesign -dv` and `codesign -d --entitlements -`; whether an inserted marker dylib loads when the interpreter is started directly, through `/usr/bin/env` and through `/bin/sh -c`; `sys.getdlopenflags()`, `ctypes.DEFAULT_MODE`; and `dlsym(RTLD_DEFAULT, "cblas_ddot")` before any import.
6. **Row-major parity on Accelerate.** Netlib LAPACKE 3.12.1 built twice with a one-line `lapacke_mangling.h` (`#define LAPACK_GLOBAL(lc,UC) lc##$NEWLAPACK`, and `$NEWLAPACK$ILP64` with `LAPACK_ILP64`) plus a local `LAPACKE_lsame`, so the reference and the tricks both run Accelerate's LAPACK. The checker of [Row-major LAPACKE without transposition](row-major-lapacke.md), unchanged except for its headers, at n = 200, LP64 and ILP64, with `VECLIB_MAXIMUM_THREADS=1` and default threading.
7. **Install-name matching.** An extension module built `-bundle -undefined dynamic_lookup` against `@rpath/libblasius.0.1.dylib`, with no `LC_RPATH`. In each Python: import with no preload; after `ctypes.CDLL(<absolute path>, RTLD_LOCAL)`; after the same with `RTLD_GLOBAL`. Then `dlsym(RTLD_DEFAULT, …)` for the stand-in's names (`blasius_probe_version`, a weak `cblas_ddot`) before and after the import.
8. **Two-level isolation.** The Linux isolation harness ported without rebinding. Fixtures: a provider that calls its own exported `LAPACKE_dgeqrf_work` and an internal `dlarf1f_`, built two-level, `-interposable`, `-flat_namespace`, and with weak definitions of its own API names; each loaded `RTLD_LOCAL` while a library exporting the same names, strong or weak, is linked into the executable or `dlopen`ed `RTLD_GLOBAL`. Real providers (Homebrew OpenBLAS and both scipy-openblas wheels), each `RTLD_LOCAL` with verified work: alone; with stub stand-ins for all 2626 plain and `_64` BLASius names, weak or strong, linked or `dlopen`ed `RTLD_GLOBAL`; with an all-names intruder of the provider's own exports global, `gotoblas_init` included; with a second real OpenBLAS global; and all three rotating under 8 callers. Header flags and weak exports of each provider were listed.

- **ArmPL.** Installed non-interactively (`.tgz`, then `.dmg`, then `*_install.sh -y --install_dir=`). Install names, dependencies and `LC_RPATH` of `libarmpl_lp64.dylib`, `libarmpl_lp64_mp.dylib` and the bundled `libomp.dylib`. A probe opening each by absolute path and running a threaded routine, reporting `omp_get_max_threads` and CPU over wall time: nothing preloaded; the bundled `libomp.dylib` preloaded by absolute path; Homebrew's `libomp` preloaded; `DYLD_LIBRARY_PATH` set to ArmPL's `lib`.
- **Homebrew OpenBLAS.** `brew --prefix openblas`, the install name and dependencies, and which candidate paths exist.
- **Rename and localize.** OpenBLAS v0.3.34 built per width as a static archive with `NOFORTRAN=1 C_LAPACK=1` (the ILP64 one with `INTERFACE64=1`), target auto-detected. The 2828 `cblas_*`/`LAPACKE_*` names renamed to `bl_<w>_*` and the other globals localized three ways: (A) `ld -r -all_load lib.a -alias_list … -exported_symbols_list …` with ld-prime; (A′) the same with `-ld_classic`; (B) `ld -r -all_load`, then `llvm-objcopy --redefine-syms`, then `ld -r -exported_symbols_list`. Both widths linked into one binary; `ddot`, `dgemm` and `dgesv` checked in each width, sequentially and from 4 threads running both widths at once.

## Results

Every item gave the same result on macOS 15 and macOS 26 except where a difference is listed.

### 1–2. Accelerate names, LAPACKE and `lsame`

- `dlsym` finds all six names, and `dgemm` and `dgesv` give correct results through each pointer.
- `libBLAS` has 310 `$NEWLAPACK` and 310 `$NEWLAPACK$ILP64` exports on macOS 15, and 326 of each on macOS 26. `libLAPACK` has 2054 of each.
- **No `LAPACKE_*` symbol** in either dylib or through `dlsym`, in any family.
- **No `lsame$NEWLAPACK`**, only the legacy `lsame_`; the `lsamen` variants exist in all families. Netlib LAPACKE's `LAPACKE_lsame` calls Fortran `lsame`, so a LAPACKE Adapter built from netlib must supply its own `LAPACKE_lsame`.

### 3. `BLASSetThreading`

| | macOS 15 | macOS 26 |
|---|---|---|
| SINGLE, all three families | CPU/wall about 1.0 for `dgemm` and `dgetrf` | about 1.0 |
| MULTI | CPU/wall 2.0 to 2.7, 4 to 5 threads in the task, legacy family included | **about 1.0 with 1 thread**, yet about 3× faster than SINGLE on macOS 15 |
| Scope | **per thread**: a new pthread reads MULTI after the main thread set SINGLE | the same |
| `VECLIB_MAXIMUM_THREADS=1` | overrides it: MULTI stays at about 1.0 with 1 thread | — |

On macOS 26 the work does not appear as worker threads at this size, so CPU over wall time can't show `BLASSetThreading`'s reach there; the legacy-family result rests on macOS 15. The LP64 `cblas_idamax` return register came back with clean upper bits in this sample, which does not show it always will.

### 4. Weak stub against an inserted provider

All three Consumers carry a `<weak-def-coalesce>` bind for `cblas_ddot`.

| Inserted dylib | Result, all three Consumers |
|---|---|
| none | weak stub |
| strong `cblas_ddot` only (no `MH_WEAK_DEFINES`) | **weak stub: no override** |
| strong `cblas_ddot` plus one dummy weak definition | **provider wins**; `DYLD_PRINT_BINDINGS` shows the weak-def lookup choosing it |
| `__interpose` shim | **interposed** |

The `DYLD_INTERPOSE` macro's header is not in the SDK; the macro had to be written out.

### 5. Pythons

| Python | Signing | Relevant entitlements | `DYLD_INSERT_LIBRARIES` (SIP off) |
|---|---|---|---|
| Xcode command-line tools `/usr/bin/python3` 3.9 | Apple, not hardened | none | an arm64e platform binary: an arm64 inserted dylib aborts the launch |
| Homebrew 3.13 | ad-hoc | none | honoured |
| python.org 3.14, and a python.org framework build of 3.13 | hardened runtime, team-signed | `allow-dyld-environment-variables`, `disable-library-validation` | honoured |
| python-build-standalone 3.13 | ad-hoc, linker-signed | none | honoured |
| conda-forge 3.14 | ad-hoc | none | honoured |

- Every Python reports `sys.getdlopenflags() == RTLD_NOW` (`0x2`), with neither `RTLD_LOCAL` nor `RTLD_GLOBAL`, so extension modules load **global** on dyld. `ctypes.DEFAULT_MODE` is `RTLD_LOCAL` (`0x4`).
- Through `/usr/bin/env` or `/bin/sh -c`, every insertion aborted on the arm64e system binary instead of being stripped, because SIP was off.
- In every Python except conda-forge's, `dlsym(RTLD_DEFAULT, "cblas_ddot")` already resolves before any import, to Accelerate's legacy `libBLAS.dylib`, which the interpreter's system frameworks pulled in.

### 6. Row-major parity on Accelerate

The four runs (LP64 and ILP64, single and default threading) gave identical results.

| Path | Result on Accelerate | On OpenBLAS (Linux x86_64) |
|---|---|---|
| In-place transpose: square `dgetrf` (including `lda > n`, padding untouched), `dgeev` (A, w, VR), `dgees`, `dgehrd`, `dsytrd` (both `uplo`), `dsyevd`/`zheevd` (both `jobz`, both `uplo`) | **bitwise identical** to netlib | bitwise |
| `orgqr`/`ungqr` through `orglq`/`unglq` with `conj(tau)` | 2.9 to 4.1e-16 (1.3 to 1.8 eps) | ≤ 4.7e-16 |
| `potrf` `uplo` flip | ≤ 3.6e-15 (≤ 16 eps) on macOS 15; **bitwise** on macOS 26 | ≤ 3.6e-15 |
| `geqrf` through `gelqf` plus `conj(tau)` | ≤ 5.6e-14 (≤ 253 eps) | ≤ 2.3e-14 |
| `syevd`/`heevd` `jobz='N'` `uplo` flip | ≤ 1.2e-13 (≤ 554 eps) | ≤ 1.5e-13 |
| `getrs` through right-side `trsm` | ≤ 3.2e-14 (≤ 145 eps) | ≤ 7e-14 |
| `gesdd` U↔VT swap | 34 to 94 of 200 vectors change sign | 39 to 151 of 200 |
| `syevd` `jobz='V'` `uplo` flip | 94 to 101 of 200 vectors change sign; `heevd` all 200 change phase | 93 to 101 of 200; `heevd` all 200 |

The trailing hidden-length arguments of the Fortran calls are harmless here.

### 7. `ctypes` preload against `@rpath/libblasius`

In all five Pythons that could build the extension:

- With no preload, the import fails (`Library not loaded`).
- After `ctypes.CDLL(<absolute path>, RTLD_LOCAL)`, the import **succeeds**: dyld matches the loaded image by install name. The preloaded library's names stay out of global scope before and after the import.
- After an `RTLD_GLOBAL` preload, the import succeeds and the names are global.

### 8. Two-level isolation

- **Fixtures.** Two-level and `-interposable` providers keep their own calls (own `LAPACKE_dgeqrf_work`, own `dlarf1f_`) against strong or weak globals, linked or `dlopen`ed `RTLD_GLOBAL`. Flat-namespace providers are **captured** in every case. A provider that weakly defines its own API names is **captured by weak globals**, though not by strong ones: weak coalescing ignores the `RTLD_LOCAL` image.
- **Real providers.** Homebrew OpenBLAS and both scipy-openblas wheels all set `MH_WEAK_DEFINES`, but their weak names are toolchain runtime only (`___emutls_get_address`, `___emutls_register_common`, and `___gcc_nested_func_ptr_*` for Homebrew), with no BLAS or LAPACK name. **Every case passes**: alone; with weak or strong stub stand-ins linked or global; with an all-names intruder global; with a second real OpenBLAS global (scipy-openblas64 against scipy-openblas32, and either scipy-openblas against Homebrew); and rotating all three under 8 callers.
- **Thread stacks.** scipy-openblas crashes with SIGBUS when called from a thread with macOS's default 512 KiB secondary-thread stack, even alone, and passes with 16 MiB. Homebrew OpenBLAS is fine at 512 KiB.

### ArmPL and Homebrew OpenBLAS

- `libarmpl_lp64.dylib` (serial) loads and runs by absolute path.
- `libarmpl_lp64_mp.dylib` **fails** by absolute path: `@rpath/libomp.dylib` is not found, because its `LC_RPATH` entries are the vendor's build paths.
- **Preloading ArmPL's own `lib/libomp.dylib` by absolute path makes `_mp` load and run threaded** (`omp_get_max_threads` 3, CPU/wall 2.46): its install name is `@rpath/libomp.dylib`, so dyld matches it. Preloading Homebrew's `libomp` does not work (a different install name). `DYLD_LIBRARY_PATH` set to ArmPL's `lib` also works.
- Homebrew OpenBLAS is keg-only at `/opt/homebrew/opt/openblas/lib/libopenblas.dylib`, install name `/opt/homebrew/opt/openblas/lib/libopenblas.0.dylib`; there is no `/opt/homebrew/lib/libopenblas.dylib`. It depends on `libomp` and on Homebrew's `libgfortran` and `libquadmath`.

### Rename and localize on Mach-O

| | macOS 15, ld-1167 | macOS 26, ld-1267 |
|---|---|---|
| Build | about 3 min per width on 3 cores; target auto-detected as generic ARMV8 | — |
| Methods A, A′, B | all work in both widths | a raw `ld -r` is **rejected** without `-platform_version` (`Missing -platform_version option`); with `-platform_version macos 15.0 <sdk>`, all work |
| Unprefixed globals in the linked binary | 0 | 0 |
| `ddot`, `dgemm`, `dgesv` | correct in both widths, sequentially and with 4 threads running both widths at once (worst 4.9e-13) | correct, sequentially and concurrently |
| Undefined symbols | `libSystem` only | — |

`-ld_classic` warns on Xcode 26 that it is deprecated and will be removed, so method A or B with ld-prime is the one to keep. Going through `clang -r` or `-Wl,` passes `-platform_version` to every ld.

## Conclusion

- Accelerate's three symbol families are reachable by `dlsym` with `$` in the name and compute correctly, but Accelerate has **no LAPACKE**, and a netlib-derived LAPACKE Adapter over it must bring its own `LAPACKE_lsame`.
- `BLASSetThreading` is per thread, reaches the legacy family on macOS 15, and yields to `VECLIB_MAXIMUM_THREADS`.
- On dyld a weak stub is overridden by an inserted provider only when that provider has some weak definition, and always by `__interpose`; the details are in [macOS dyld override mechanics](macos-dyld-override.md).
- Python extension modules load global on macOS, and Accelerate's legacy CBLAS is already in global scope in most Pythons, so a provider must never be probed for through `RTLD_DEFAULT`.
- The row-major `exact` tier (in-place transposition) is bitwise on Accelerate too, and the copy-free tricks stay within the deviation measured on OpenBLAS.
- A `ctypes` preload by absolute path satisfies an `@rpath` dependency by install name and stays local, so rpath can stay the primary route with the preload as a fallback.
- **Two-level namespaces isolate real providers**, so macOS needs no rebinding. Providers built flat, and providers that weakly define CBLAS/LAPACKE names, are capturable and worth a warning.
- ArmPL `_mp` works when its bundled `libomp.dylib` is preloaded by absolute path first; Homebrew OpenBLAS is found only at its keg path.
- The Shipped baseline's rename-and-localize step works on Mach-O without GNU `objcopy`, given `-platform_version` on Xcode 26.

## Limits

- **SIP was disabled on every machine.** Stripping of `DYLD_*` by SIP-protected binaries (`/usr/bin/env`, `/bin/sh`, `/usr/bin/python3`) is stated from the documentation and the signing data, not observed.
- **GitHub-hosted runner virtual machines on Apple M1 only.** No physical Mac, no other Apple silicon, and no macOS x86_64. These are standalone probes, not BLASius, which has been built and run on an Intel Mac since (macOS 15.8.5), and not on Apple Silicon.
- **Not measured:** the Consumer direction of capture, including an `MH_WEAK_DEFINES` provider `dlopen`ed after a Consumer bound (see [Consumer capture on macOS](macos-consumer-capture.md), run on an Intel Mac); ArmPL ILP64; Accelerate's threading reach on macOS 26 at a size where it shows; the `-platform_version` flag with ld-1167 (Xcode 16).
- The cause of scipy-openblas's crash on 512 KiB thread stacks was not investigated.
- The scipy-openblas wheel versions were not recorded.

## Used by

- [ADR 0001: targeted rebinding for provider isolation on Linux](../adr/0001-targeted-rebinding-for-provider-isolation.md), for relying on two-level namespaces on macOS
- [ADR 0006: Shipped baseline built from source through a rename-and-localize pipeline](../adr/0006-shipped-baseline-built-from-source-with-rename-and-localize.md), for the Mach-O rename step
- [ADR 0007: default search is baseline-first, and `auto` is an opt-in](../adr/0007-default-search-is-baseline-first-with-auto-opt-in.md), for the Accelerate, ArmPL and Homebrew OpenBLAS entries
- [ADR 0008: a Gap is served by the Baseline provider](../adr/0008-a-gap-is-served-by-the-baseline-provider.md), for the LAPACKE Adapter over Accelerate
- [Providers: finding a provider word's library](../PROVIDERS.md#12-finding-a-provider-words-library), for ArmPL's OpenMP runtime preload on macOS
- [Adopting BLASius in a Consumer](../ADOPTING.md#10-macos), its macOS section
- [macOS dyld override mechanics](macos-dyld-override.md)
