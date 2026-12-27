<!-- SPDX-License-Identifier: Apache-2.0 -->
# Licensing

This page is for anyone who redistributes BLASius, builds it with gfortran, or adds a file to the repository. If you only use BLASius, you need nothing from it.

- **Redistributing a package, wheel, release archive or install tree:** keep the licence files that are in it ([below](#redistributing-blasius-binaries)).
- **Redistributing one self-contained binary:** ship [NOTICE](../NOTICE) with it.
- **Building with gfortran:** its runtime libraries bring terms of their own ([below](#fortran-lapack-and-the-gfortran-opt-in)).

BLASius is licensed under the Apache License, Version 2.0 ([LICENSE](../LICENSE)). It also builds and ships BSD-licensed code from OpenBLAS, Reference LAPACK, LAPACKE and GotoBLAS, and, in a Shipped baseline built with LLVM Flang (the Linux default), object code from the LLVM Flang runtime. [NOTICE](../NOTICE) lists each of these with its version, upstream link and SPDX licence ID, and reproduces its notice verbatim. This page says which binaries contain what, which notices travel with them, and how files in this repository are tagged.

This is a reading of the licences, not legal advice.

## What ships, and under which licences

| Artefact | Contains | Licences (SPDX) |
|---|---|---|
| `libblasius` (shared or static) | BLASius code, and, with `BLASIUS_FORTRAN_ADAPTERS=ON` (the default), the LAPACKE Adapter compiled from Reference-LAPACK 3.12.1's LAPACKE and the CBLAS Adapter generated from its CBLAS (fetched at configure time, pinned in `ext/ref-lapack.pin`) | Apache-2.0, BSD-3-Clause, BSD-3-Clause-Open-MPI |
| `libblasius_openblas_lp64`, `libblasius_openblas_ilp64` (the Shipped baseline) | OpenBLAS 0.3.34, which includes GotoBLAS2 code, Reference LAPACK (`lapack-netlib`) and LAPACKE; built with LLVM Flang (the Linux default), also the Flang runtime `flang_rt`, linked in statically | BSD-3-Clause, BSD-3-Clause-Open-MPI, BSD-2-Clause-Views; with Flang also Apache-2.0 WITH LLVM-exception |
| Headers, CMake package files | BLASius code | Apache-2.0 |

The shipped code is under these permissive licences only, whether the baseline's LAPACK is Fortran built with LLVM Flang (the Linux default, ADR 0011) or `C_LAPACK` (the default elsewhere, ADR 0006).

**The LLVM Flang runtime.** A Flang-built baseline embeds `flang_rt` object code: Flang links its runtime statically and the baseline build localizes it, so the libraries need only libc, libm and the loader. `flang_rt` is Apache-2.0 WITH LLVM-exception. The exception lets object code that a compile embeds be redistributed without the Apache-2.0 notice conditions (Sections 4(a), 4(b) and 4(d)), so no duty follows from it; `NOTICE` lists it anyway as an acknowledgement, and a Flang-built baseline installs the runtime's licence as `flang-rt-LICENSE.TXT` with the other upstream notices. LAPACK itself is the same BSD code in either flavour.

## Installed licence files

`cmake --install` puts BLASius's licence files under `share/licenses/blasius/`:

- `LICENSE`: BLASius's own licence.
- `NOTICE`: the third-party notices.
- `LICENSES/`: one full text per licence ID used in the repository, as `<ID>.txt`.

The Shipped baseline also installs the upstream notices from the OpenBLAS source it was built from, unchanged, under `<libdir>/blasius/licenses/` (`OpenBLAS-LICENSE`, `LAPACK-LICENSE`, `GotoBLAS_00License.txt`), plus, when built with LLVM Flang, `flang-rt-LICENSE.TXT` (the LLVM Flang runtime's licence, `ext/baseline/licenses/`).

The archives on a GitHub release ([BUILDING.md](BUILDING.md#without-python)) are made from the files of the wheels, so they hold the same code under the same licences. `LICENSE`, `NOTICE` and `LICENSES/` are at the top of the folder, and again under `share/licenses/blasius/`; the upstream notices are in `lib/blasius/licenses/`. A release fails when an archive lacks one of these files ([RELEASING.md](RELEASING.md#the-archives-without-python)).

The `blasius` wheel and sdist declare `License-Expression: Apache-2.0 AND BSD-3-Clause AND BSD-3-Clause-Open-MPI AND BSD-2-Clause-Views AND Apache-2.0 WITH LLVM-exception` and list `LICENSE`, `NOTICE` and `LICENSES/*.txt` as `License-File` entries (PEP 639); the wheel also carries the upstream notices above inside its library tree ([WHEELS.md](WHEELS.md)).

## Redistributing BLASius binaries

The BSD licences above require a binary redistribution to reproduce their copyright notices, conditions and disclaimer in its documentation or other materials. How that applies depends on how the Shipped baseline is delivered (`BLASIUS_BASELINE_LINK`, ADR 0006):

- **`shared`** (the default): the baseline libraries sit in `<libdir>/blasius/`, and the notices are installed next to them and under `share/licenses/blasius/`. Anyone redistributing the install tree, or a package or wheel built from it, keeps those files with it.
- **`embedded`**: the OpenBLAS, LAPACK and GotoBLAS code is linked into one self-contained binary, a static one when `libblasius` is static. **Anyone redistributing such a binary must carry the BSD notices with it**: ship `NOTICE` (or the three upstream notice files) in the binary's documentation or alongside it. Nothing inside the binary does this for you. The install puts the three upstream notice files under `share/licenses/blasius/baseline/`, since there is no `<libdir>/blasius/`.
- **`none`**: no baseline code is built. `libblasius` still contains the LAPACKE and CBLAS Adapters unless `BLASIUS_FORTRAN_ADAPTERS=OFF`, so the LAPACKE and Reference LAPACK notices in `NOTICE` still apply.

A static `libblasius` carries both Adapters into every program that links it, so the same applies to programs linked against `libblasius.a`.

## Fortran LAPACK and the gfortran opt-in

On Linux the Shipped baseline's LAPACK is Fortran built with LLVM Flang (ADR 0011), whose runtime is embedded as described above. Elsewhere it is `C_LAPACK`, with no Fortran runtime. `-DBLASIUS_FORTRAN_COMPILER=gfortran` builds the Fortran LAPACK with gfortran instead, and the Shipped baseline then depends on gfortran's runtime libraries, **libgfortran and, from an old GCC, libquadmath**. These come with the compiler, not with BLASius, and are under their own licence terms, not the permissive licences above.

**`libquadmath` comes only with an old libgfortran.** `libquadmath` is LGPL-2.1-or-later with no runtime exception. It reaches the Shipped baseline through `libgfortran`, never directly. A `libgfortran` from GCC 12 and older needs it (Ubuntu 22.04, Debian 12, RHEL and Alma 8 and 9, manylinux_2_28). One from GCC 13 or newer doesn't: GCC 13.3.1 (Fedora 39) and GCC 14 and newer (Ubuntu 24.04, Debian 13, Fedora 43, Arch) measured clean, and it never appears on aarch64 ([evidence](#measured-libgfortran-dependencies)). LLVM Flang's runtime doesn't need it either. So the Fortran flavour with a `libquadmath` closure is possible only with an old gfortran, and BLASius permits it as an **opt-in under `BLASIUS_LGPL_DEPS`**. Development presets never select it (gfortran is only ever an explicit choice).

**The wheels never use gfortran.** The Linux wheels ship the Fortran flavour built with the official LLVM release compiler ([WHEELS.md](WHEELS.md#the-linux-baseline-stage)), so they carry no `libgfortran`, no `libquadmath` and no OpenMP runtime: the Flang runtime is linked in statically (Apache-2.0 WITH LLVM-exception). The release `flang` binary itself loads `libquadmath.so.0` when it runs, so the stage container installs it as a build tool; it reaches no object, library or wheel, and the closure check of the wheels (`wheels.audit`) and `BLASIUS_LGPL_DEPS=refuse` enforce that. The macOS wheel build uses `C_LAPACK`: a Flang-built baseline has not been measured there.

**The obligations those runtime libraries bring fall on whoever opts in.** If you build with gfortran and redistribute the result, check and meet the terms of the runtime libraries you ship or link. BLASius doesn't ship them and doesn't carry their notices. The same applies to any later baseline built with a Fortran compiler.

### `BLASIUS_LGPL_DEPS`

`BLASIUS_LGPL_DEPS=warn|quiet|refuse` (CMake cache option, default `warn`) is the **build's policy** on a library from the deny-list in the Shipped baseline's dependency closure. The deny-list is [`ext/baseline/lgpl_denylist.txt`](../ext/baseline/lgpl_denylist.txt), the one place it lives, and holds `libquadmath`. The option acts at configure and test time only: nothing licence-related happens when a provider loads, so a provider you name loads whatever its dependencies are, with no check, no Warning and no refusal.

| Value | Effect at configure time |
|-------|--------------------------|
| `warn` | A STATUS note names the library and its licence, e.g. `Shipped baseline (Fortran, gfortran 12) depends on libquadmath (LGPL-2.1-or-later, no runtime exception); BLASIUS_LGPL_DEPS=warn` |
| `quiet` | No note |
| `refuse` | Configure fails, and the message points to LLVM Flang (`-DBLASIUS_FORTRAN_COMPILER=flang`) or `C_LAPACK` (`-DBLASIUS_LAPACK_FLAVOUR=C`) |

The closure is read before the baseline is built: for a Fortran baseline built from source, from a small shared library the chosen Fortran compiler links (it carries the compiler's runtime); for a prebuilt baseline (`BLASIUS_BASELINE_DIR`), from its files. A `C_LAPACK` baseline from source has no Fortran runtime, so it prints nothing for any value. Reading means `readelf -d` on ELF and `otool -L` on Mach-O, recursively over `DT_NEEDED` entries; a library that can't be found is still matched by name. Nothing is loaded or run.

The `licensing.closure` test (label `licensing`) does the same over the files of the built Shipped baseline (`blasius_openblas_<width>`, or `libblasius` with an embedded baseline). Under `warn` and `quiet` it passes and reports a deny-listed library; under `refuse` it fails if one is found. A static `libblasius` with an embedded baseline links the baseline into the Consumer, so there is nothing of its own to scan. The `licensing.lgpl_deps.*` tests exercise every case with a stand-in `libquadmath.so.0` and a gfortran wrapper that links it, so they need no old compiler; they run on Linux only.

This is the builder's policy, not the project's support table: which system providers are supported, and from which `libgfortran`, is in [PROVIDERS.md](PROVIDERS.md#41-licence-facts).

### Measured libgfortran dependencies

`readelf -d` NEEDED entries of the system `libgfortran.so.5`, measured in November 2026:

| Source | GCC | Needs `libquadmath.so.0` |
|--------|-----|--------------------------|
| manylinux_2_28 (AlmaLinux 8, `libgfortran-8.5.0`) | 8.5 | yes |
| Fedora 39 (`libgfortran-13.3.1-3.fc39`) | 13.3.1 | **no** (`libm`, `libgcc_s`, `libc`) |
| Arch, GCC 16 | 16 | no |
| Ubuntu 24.04, Debian 13, Fedora 43 | 14 and newer | no |

The GCC 13 row is one distribution's build, so the floor rests on Fedora 39 alone.

## SPDX tags and REUSE

The repository follows the [REUSE](https://reuse.software) specification, so every file's licence is machine-checkable:

- **Source files** start with a one-line `SPDX-License-Identifier` comment naming `Apache-2.0`, in the file's own comment syntax, after any shebang line (`// …` or `/* … */` in C and C++, `# …` in CMake, Python, shell, YAML).
- **Copyright** for every BLASius file ("Lee James O'Riordan" and "The BLASius contributors") comes from [REUSE.toml](../REUSE.toml), so files don't repeat it.
- **Files that can't carry a comment, or whose bytes are test input**, get their licence from `REUSE.toml` instead: Markdown, JSON, and the TOML parser corpus and golden output under `src/config/`.
- **Generated files** get the tag from their generator's template (`tools/gen_*.py`), so regenerating keeps it. Most are made by the build ([DEVELOPMENT.md](DEVELOPMENT.md#generated-files)).
- **Third-party files** keep their original notices byte for byte. Add an annotation to `REUSE.toml` with their own licence ID and copyright instead of editing them, and add the licence text with `.venv/bin/reuse download <ID>`.

Check with `ctest --preset default -L licensing`, which runs:

- `licensing.reuse`: `reuse lint` on the whole tree. It fails on any file without licence information.
- `licensing.untagged`: proves that check fails on an untagged file.
- `licensing.install`: checks the licence files install under `share/licenses/blasius/`.
- `licensing.notice`: checks that `NOTICE` names the pinned OpenBLAS version and reproduces the LAPACK and LAPACKE licences of the pinned Reference-LAPACK verbatim. It runs only with `BLASIUS_FORTRAN_ADAPTERS=ON`, whose build has those sources.

The tests take `reuse` from the tooling venv (`.venv`, or `BLASIUS_VENV`; create it with `/usr/bin/python3 tools/ci/bootstrap.py`). Without it, the two `reuse` tests report Skipped rather than Passed. These tests are the only check of the rules above.
