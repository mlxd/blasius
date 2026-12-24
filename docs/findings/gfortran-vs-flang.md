<!-- SPDX-License-Identifier: Apache-2.0 -->
# gfortran or LLVM Flang for the Fortran LAPACK baseline

## Question

The Shipped baseline is OpenBLAS with LAPACK either as OpenBLAS's f2c translation (`C_LAPACK`) or as the reference Fortran source. If Fortran, which compiler: gfortran or LLVM Flang? Compared on the LAPACK test suite, the stability of the results under different stack sizes, performance, the runtime dependency closure and its licences, wheel size, and aarch64 correctness. And what does a Flang build need that a gfortran build does not?

## System

- Linux x86_64, AMD Zen 3, 8 physical cores. Builds at `-j8`, runs pinned to cores 0–7.
- GCC and gfortran 16.2.1. LLVM Flang 23.1.5, built from the `llvm-project` 23.1.5 source against the system LLVM and Clang 23.1.1 (so its driver reports 23.1.1).
- aarch64 emulated with `qemu-aarch64-static` 11.1.2, correctness only. gfortran and GCC 14.2.0 from a distribution's aarch64 cross packages, in an x86_64 container. Flang 23 cross-compiling with `--target=aarch64-linux-gnu`, Clang 23 for C, an aarch64 sysroot, and an aarch64 `flang-rt` and compiler-rt builtins built from the same 23.1.5 source.
- OpenBLAS 0.3.34, `DYNAMIC_ARCH`, pthreads threading, both widths, built through BLASius's rename-and-localize pipeline.

## Method

- **Three flavours per width:** `C_LAPACK` built with GCC 16; Fortran LAPACK built with gfortran 16; Fortran LAPACK built with Flang 23. The C parts are built with GCC 16 in all three on x86_64, so only the Fortran compiler changes.
- **LAPACK test suite.** The reference LAPACK `TESTING` drivers (`xlintst*`, `xeigtst*` with each input file), built with the same Fortran compiler as the library and linked against the localized baseline: 94 driver runs per width, plus a check that names outside the API are absent. A run fails on a crash, an "N out of M failed" line, or an error-exit line. A cross check swapped the drivers (gfortran drivers against the Flang library and the reverse). Per-run test counts were tallied, and the `output.txt` files compared with timing lines removed.
- **Stack.** Every failing run was rerun at the default 8 MiB stack, at `ulimit -s unlimited` with `OMP_STACKSIZE=1G`, and at 1 MiB; the full Fortran suites also at 256 KiB.
- **Probes.** A query of the shipped library's `LWMIN` for `DSYEVD_2STAGE` at N = 2; a call of `dggbal_` on a badly scaled 6×6 pencil in all six libraries.
- **Performance.** A C program opens each width's library with `dlopen` and calls the prefixed Fortran-ABI `dgemm`, `dgetrf`, `dgeqrf`, `dsyevd`, `dgesdd`, `zheevd` and `zpotrf` on fixed-seed random input (symmetric for `dsyevd`, Hermitian positive definite for `zheevd` and `zpotrf`), at n = 250, 1000 and 2000, with `OPENBLAS_NUM_THREADS` = 1 and 8. The input copy is excluded and workspace queried beforehand. Best of 7 (best of 3 at n = 2000), flavours interleaved per cell, and the result summaries compared across flavours. Outliers were rerun twice, best of 9.
- **Closure and size.** `readelf -d` `DT_NEEDED` followed recursively; stripped library sizes, and a deflate-6 zip of both widths' stripped libraries as the baseline's share of a wheel. In `manylinux_2_28`, an attempt to link the baseline with `-static-libgfortran`.

## Results

### LAPACK test suite, x86_64

| Flavour | Failing driver runs per width | Tests counted (both widths) |
|---|---:|---:|
| `C_LAPACK` | 20 | 13,762,272 (crashing runs stop early) |
| Fortran, gfortran | 8 | 20,799,364, 0 over threshold |
| Fortran, Flang | 8 | 20,799,364, 0 over threshold |
| Either cross pairing | 8 | — |

| Driver runs | `C_LAPACK` | gfortran | Flang |
|---|---|---|---|
| `xlintsts_stest`, `xlintstd_dtest` | 7 error-exit lines (`?LASWLQ`/`?LATSQR` INFO) | pass | pass |
| `xlintst{c,z,zc}`, `xlintstrf{c,z}`, `xeigtstc_{csb,csg}`, `xeigtstz_{zsb,zsg}`, `xeigtst{c,z}_{sep,se2}` | SIGSEGV in `?latms_` → `?laghe_` → `?dotc_k` | pass, except `sep`/`se2` below | the same as gfortran |
| `xeigtstc_gsv` | 1 over threshold (`NaN in BETA(4)`) | pass | pass |
| `xeigtst{s,d,c,z}_{sep,se2}` | `s`, `d`: 2 error exits (`?SYEVD_2STAGE` INFO 8, expected 10, and `?SYEVR_2STAGE`); `c`, `z`: the SIGSEGV above | 1 error exit: `?SYEVD_2STAGE`/`?HEEVD_2STAGE` INFO 8, expected 10 | the same |

- 173 of the 188 `output.txt` files are byte-identical between gfortran and Flang; 8 differ only in list-directed integer formatting, 7 in the `gbal`/`gbak` values below.
- **The 8 shared failures come from testing a localized library.** The test overrides `ILAENV2STAGE` to get a small workspace bound, but a localized baseline calls its own copy, so its `LWMIN` for N = 2 is 2257 (measured, `C_LAPACK` and gfortran alike) and it reports argument 8 (LWORK) before argument 10 (LIWORK). It is a known failure for every flavour.
- **The `C_LAPACK` crashes are an ABI mismatch:** the f2c `claghe.c`/`zlaghe.c` pass a hidden result pointer to a `cdotc_` that returns by value, so the callee reads stack garbage.

### `gbal`/`gbak`, which the gate does not check

These drivers print only a "largest test error", so no pass or fail is parsed.

| Library | `xeigtstc_cgbak` | `xeigtstd_dgbal` |
|---|---|---|
| `C_LAPACK` LP64 / ILP64 | 0.796E+04 / 0.796E+04 | 0.246D-01 / 0.246D-01 |
| gfortran LP64 / ILP64 | 0.421E-01 / **0.796E+04** | 0.200D-05 / **0.246D-01** |
| Flang LP64 / ILP64 | 0.421E-01 / 0.421E-01 | 0.200D-05 / 0.200D-05 |

The cross check moves the large value with the gfortran ILP64 library. The `dggbal_` probe gives identical scalings in all six libraries, and on aarch64 every flavour shows 0.796E+04, so this reads as rounding sensitivity in one test input, not a defect. 7960 eps in single precision is about 5e-4 relative error; the `dgbal` values are below 1 eps.

### Stack size

| Flavour | Reran | 8 MiB | unlimited, `OMP_STACKSIZE=1G` | 1 MiB |
|---|---|---|---|---|
| `C_LAPACK` | all 40 failures | 40 fail | identical kinds | identical kinds |
| gfortran, Flang | `xeigtst*_{sep,se2}` | 16 fail | identical | identical |

The `?laghe` crash happens at every stack size; where a run dies varies with ASLR, not the limit. The full Fortran suites pass the same at 1 MiB as at 8 MiB; at 256 KiB the drivers themselves crash (101 failing with gfortran-built drivers, 19 with Flang-built). `OMP_STACKSIZE` has no reader: the pthreads baseline has no OpenMP runtime.

### Performance (LP64, seconds, best of N)

| Kernel | n | Threads | `C_LAPACK` | gfortran | Flang |
|---|---:|---:|---:|---:|---:|
| `dgeqrf` | 2000 | 1 | 0.2703 | 0.2706 | 0.2701 |
| `dsyevd` | 2000 | 1 | 1.1609 | 1.1642 | 1.1588 |
| `dgesdd` | 2000 | 1 | 2.2971 | 2.3112 | 2.3108 |
| `zheevd` | 2000 | 1 | 4.9535 | 4.9900 | 4.9114 |
| `dgeqrf` (rerun) | 2000 | 8 | 0.0731 / 0.0730 | 0.0708 / 0.0713 | 0.0722 / 0.0713 |
| `zheevd` (rerun) | 1000 | 8 | 0.151 / 0.152 | **0.161 / 0.161** | 0.154 / 0.154 |
| `zheevd` (rerun) | 2000 | 8 | 0.975 / 0.974 | **1.068 / 1.046** | 0.980 / 0.997 |

- At 1 thread no kernel differs by more than about 2% between any two flavours. `dgemm`, `dgetrf` and `zpotrf` run OpenBLAS-native code in all three, and their first-pass 8-thread spreads of 12–20% vanished on rerun.
- At 8 threads, gfortran is 6–9% slower on `zheevd`, and both Fortran flavours are 2–3% faster than `C_LAPACK` on `dgeqrf`.
- ILP64 matched LP64. Result summaries agreed to 1e-9 relative across flavours in every cell.

### Closure, licences and size

| Flavour | Recursive closure | Two-width zip, x86_64 | Two-width zip, aarch64 |
|---|---|---|---|
| `C_LAPACK` | `libm`, `libc`, the loader | 32.10 MB | 19.90 MB |
| gfortran | plus `libgfortran.so.5`, `libgcc_s.so.1` (plus `libmvec` on aarch64) | 30.67 MB, plus `libgfortran` if grafted | 19.97 MB |
| Flang | `libm`, `libc`, the loader | 31.73 MB | 16.09 MB |

- gfortran imports two `libgfortran` symbols (`_gfortran_concat_string`, `_gfortran_etime`). The host's GCC 16 `libgfortran` needs no `libquadmath`, but the one in `manylinux_2_28` (GCC 8.5) does. `-static-libgfortran` fails there: gcc-toolset-14's `libgfortran.a` is not PIC (`R_X86_64_TPOFF32 against 'thread_unit'`).
- Flang links `libflang_rt.runtime.a` statically. After the version script and `--exclude-libs,ALL` the baseline exports only its prefixed API, carrying the Fortran runtime as local symbols, one copy per width. The installed `flang_rt` references no `libquadmath` symbols, only libgcc soft-float helpers. Flang's documentation says REAL(16) math needs `libquadmath` only when flang-rt is built with `FLANG_RUNTIME_F128_MATH_LIB=libquadmath`, and never on targets with a 128-bit `long double` such as aarch64.
- Flang and flang-rt are Apache-2.0 WITH LLVM-exception, which covers runtime code embedded in compiled output.
- The x86_64 Flang baseline built in 14 min 46 s for both widths, cold, at `-j8`.

### aarch64, emulated

| Flavour | Failing runs LP64 / ILP64 | Notes |
|---|---:|---|
| `C_LAPACK` (GCC 14) | 21 / 21 | the x86_64 failures, with `?laghe` also giving wrong numerics, plus `xeigtstc_ced`, `xeigtstz_zed`, `xeigtstc_nep` |
| gfortran 14 (GCC 14) | 13 / **90** | ILP64 is a broken build, below |
| Flang 23 (Clang 23) | 9 / 9 | the 8 known, plus `xeigtstd_nep` at a ratio of 20.72 against a threshold of 20 |

- **OpenBLAS keys its gfortran flags on the compiler's file name.** Its CMake sets the compiler family from the upper-cased basename of `CMAKE_Fortran_COMPILER` and adds `-fdefault-integer-8`, `-frecursive` and `-fno-optimize-sibling-calls` only for exactly `GFORTRAN`. Named `aarch64-linux-gnu-gfortran` (or `gfortran-14`), the ILP64 Fortran LAPACK compiled with 32-bit `INTEGER` behind 64-bit C interfaces, and the LP64 one without `-frecursive`. Setting `F_COMPILER` does not help, because the detection overwrites it. Flang is keyed on `CMAKE_Fortran_COMPILER_ID` and unaffected.
- The C compiler differs between flavours on aarch64 (GCC 14 against Clang 23). Flang-built drivers against the `C_LAPACK` library reproduce the complex `ced`, `zed` and `nep` failures, so those live in the GCC-built libraries.
- Every flavour prints `Error in SLALN2` in `xeigtsts_sec` on aarch64 and never on x86_64, probably from FMA contraction. The gate does not parse "Error in" lines.

### What a Flang build needs

- OpenBLAS 0.3.34's CMake already treats `LLVMFlang` like gfortran (`-DF_INTERFACE_GFORT`, `-fdefault-integer-8` for ILP64, no `-frecursive`, no `-lgfortran`); `FC=flang` worked unchanged.
- Flang rejects `-frecursive`, and does not need it: it already puts local arrays on the stack. The flag needs a compiler check.
- The Flang driver rejects `-r` and `-u` for partial links; using the C compiler for partial links works with both.
- An aarch64 cross Flang link adds `libclang_rt.builtins.a` even with `-rtlib=libgcc`, so a cross build needs aarch64 compiler-rt builtins beside the aarch64 `flang-rt`, and `-fuse-ld=lld` for `ld -r`.
- With an LLVM-only toolchain, one `llvm-objcopy --redefine-syms=… --keep-global-symbols=…` call left all 5062 renamed API symbols local; two passes (rename, then keep-global) give 5062 exports per width.

## Conclusion

On x86_64, Fortran LAPACK built with Flang gives the same LAPACK test-suite result as gfortran, removes 12 of `C_LAPACK`'s 20 failing runs per width and all its crashes, and is the only flavour whose two widths agree on `gbal`/`gbak`. The remaining failures are deterministic outcomes, not stack exhaustion. Performance is equal, except that gfortran is 6–9% slower on 8-thread `zheevd`. Flang's closure equals `C_LAPACK`'s: libc, libm and the loader, with no Fortran runtime to graft or license, while gfortran cannot be used in `manylinux_2_28` wheels without `libquadmath` and has no static PIC `libgfortran` there. On aarch64 under emulation Flang had the fewest failures. The costs of Flang are a Flang toolchain in the build, about 1 MB more per two-width wheel than gfortran on x86_64, and the build fixes listed above. Any gfortran build must hand OpenBLAS a compiler path that ends in `gfortran`.

## Limits

- **aarch64 was emulated only**, and its C compiler differs between flavours, so the complex failures there may come from GCC 14 or from emulation; real hardware should confirm the aarch64 counts.
- The root cause of the `cgbak` value was not found.
- Wall times of the gate suites and the build times ran on a shared machine and are indicative only.
- `manylinux_2_28`'s aarch64 `libgfortran` was not inspected.
- macOS was not measured.
- No GCC, glibc or other GPL or LGPL source was read; GCC and its runtimes were used only as tools and inspected as binaries.

## Used by

- [ADR 0011: the Shipped baseline's LAPACK is Fortran built with a provided LLVM Flang](../adr/0011-fortran-flang-baseline-using-a-provided-flang.md)
- [Licensing: Fortran LAPACK and the gfortran opt-in](../LICENSING.md#fortran-lapack-and-the-gfortran-opt-in)
- [Development guide: LAPACK test suite gate](../DEVELOPMENT.md#lapack-test-suite-gate)
- [Development guide: building a Flang toolchain](../DEVELOPMENT.md#building-a-flang-toolchain)
