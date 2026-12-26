---
status: accepted
---

# The Shipped baseline's LAPACK is Fortran built with a provided LLVM Flang

On Linux (x86_64 and aarch64) the Shipped baseline's LAPACK is the reference Fortran source compiled by **LLVM Flang**, not OpenBLAS's f2c translation (`C_LAPACK`). The same default applies to the CMake build, sdist installs and the published wheels. BLASius **uses** a Flang it is given and **never builds one** by default. The published Linux wheels compile the baseline with the pinned official LLVM release toolchain (`ext/baseline/llvm.pin`) against a `manylinux_2_28` sysroot, and building a Flang toolchain is a separate opt-in script (`tools/flang/build.sh`). This refines ADR 0006, whose `C_LAPACK` remains the default on macOS.

## Why

- **`C_LAPACK` can't be trusted as the reference.** On the LAPACK test suite (x86_64, OpenBLAS 0.3.34, 94 driver runs per width), it fails 20 runs per width; both Fortran builds fail 8, all of them an artefact of testing a localized library (the test's `ILAENV2STAGE` override can't reach the baseline's own copy).
  - The f2c test-matrix generators crash on a complex-return calling-convention mismatch, so most complex eigen and linear-system test programs never finish: 13.8 million tests counted against 20.8 million for the Fortran builds.
  - It reports the wrong `INFO` from `?SYEVR_2STAGE`, `?LATSQR` and `?LASWLQ`.
  - Its `lsamen_` returns false for every input.
- **Flang, not gfortran.**
  - Flang's runtime is linked statically and localized, so the baseline needs only libc, libm and the loader, the same as `C_LAPACK`.
  - gfortran in `manylinux_2_28` (GCC 8.5 runtime) pulls in `libquadmath`, which is LGPL without a runtime exception, so it can't ship; and its static runtime there is not PIC.
  - OpenBLAS applies its gfortran flags (`-fdefault-integer-8`, `-frecursive`) only when the compiler file is named exactly `gfortran`, so a cross or versioned name builds ILP64 LAPACK with 32-bit integers. BLASius passes those flags itself, by compiler ID, so its gfortran fallback avoids the trap; Flang is keyed on compiler ID by OpenBLAS already.
  - Speed is equal at 1 thread (within about 2% on every kernel measured), and gfortran's `zheevd` is 6 to 9% slower at 8 threads. Flang is the only flavour whose two widths agree on the `gbal`/`gbak` test outputs. The cost is about 1 MB more per two-width wheel than gfortran on x86_64.
- **Use, don't build.**
  - Building LLVM, MLIR and Flang takes hours per architecture.
  - `manylinux_2_28` has no Flang or MLIR package, and LLVM's release compiler needs glibc 2.34. So the compiler runs in a newer container and targets a glibc 2.28 sysroot, instead of running inside the manylinux image. The prebuilt baseline reaches the wheel build through `BLASIUS_BASELINE_DIR`.

## Consequences

- **Source builds on Linux need Flang** at or above a version floor (LLVM 20). A missing or too-old Flang is a configure error that names the escapes: `BLASIUS_FORTRAN_COMPILER=gfortran` (the documented source-build fallback) or `BLASIUS_LAPACK_FLAVOUR=C`. Nothing falls back automatically, so one command gives the same baseline on every machine.
- **The build records which Flang built the baseline.** Its version is in the baseline cache key and in a build record (`baseline-build.json`) beside the baseline libraries.
- **macOS stays on `C_LAPACK`**, because Fortran with Flang has not been measured on a Mac.
- **The aarch64 default rests on emulated runs** (`qemu-aarch64-static`), where Flang had the fewest failures (9 per width against 21 for `C_LAPACK`); the Fortran and Flang baseline has since passed the suite on aarch64 hardware with that list.
- **Licensing.** The shipped baseline embeds `flang_rt` object code (Apache-2.0 WITH LLVM-exception; the exception waives the attribution duty for embedded object code). It is listed in the acknowledgements anyway. LAPACK itself is the same BSD code in either flavour.

## Considered options

- **Keep `C_LAPACK`.** It needs only a C compiler, but its complex coverage can't run and it has the wrong-`INFO` and `lsamen_` bugs.
- **gfortran.** The same test-suite result as Flang, but it can't ship from `manylinux_2_28` (above), and it builds a wrong ILP64 LAPACK whenever OpenBLAS doesn't recognise its file name.
- **Flang for wheels, `C_LAPACK` for CMake.** Source builds and wheels would then differ in numerics and known failures.
- **Automatic fallback (Flang, then gfortran, then C) with a Warning.** Every build would succeed, but what it builds would depend on the machine, and a Warning in a nested FetchContent build is easy to miss.
- **Build Flang in a derived manylinux image for the wheels.** It keeps one container, but costs hours per LLVM bump and puts toolchain building inside BLASius. The opt-in script remains for when the sysroot route can't be used.
- **conda-forge Flang.** It runs on glibc 2.17, but it has no linux-aarch64 build.

Evidence: [gfortran or LLVM Flang for the Fortran LAPACK baseline](../findings/gfortran-vs-flang.md).
