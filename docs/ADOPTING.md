<!-- SPDX-License-Identifier: Apache-2.0 -->
# Adopting BLASius in a Consumer

This page is for a library or application that links a BLAS/LAPACK today, directly or
through a wheel such as scipy-openblas, and is moving to BLASius. It is an ordered
checklist: work through sections 1 to 6 in order, then read 7 to 10 for the hazards that
apply to you. If you are new to BLASius, build it and make a first call with
[USAGE.md](USAGE.md) before you start. To serve a program without changing it at all, see
[DROP_IN.md](DROP_IN.md) and [DROP_IN_SYSTEM.md](DROP_IN_SYSTEM.md).

Two patterns stand in for real Consumers, the same two that
[CONSUMER_STANDINS.md](CONSUMER_STANDINS.md) tests:

- **`linked`** declares its own prototypes and binds to the library at link time.
- **`loaded`** opens the library with `dlopen` and looks routines up with `dlsym` at
  run time.

## Checklist

1. [Link libblasius](#1-link-libblasius), keep it out of your wheel, `import blasius`
   first, and check your platform floors against BLASius's.
2. [Move to the exported names](#2-move-to-the-exported-names): the `blasius_` prefix,
   or a standard-name library.
3. [Keep your Fortran LAPACK calls](#3-fortran-lapack-calls), or move them to LAPACKE `_work`.
4. [Check what a source build needs](#4-building-from-source): LLVM Flang, or an explicit
   choice of another baseline.
5. [Pin one BLASius minor](#5-versions-and-pins).
6. [Make Consumer defaults only](#6-configuration-ownership), at import.
7. [Choose a binding mode](#7-binding-modes), and know what a Bypass gives up.
8. [Check how your threads meet BLASius's](#8-threads-and-openmp).
9. [On AMD's AOCL binaries, keep calling threads alive](#9-amd-aocl-and-short-lived-threads).
10. [On macOS, read what differs](#10-macos).

## 1. Link libblasius

**Put libblasius on the link line.** The Consumer needs a `DT_NEEDED` entry on
libblasius (a two-level reference on macOS), so the loader binds its references to it
and to nothing else that happens to define the same names:

| Build | Link |
|---|---|
| CMake | `BLASius::blasius` |
| meson, autotools, Makefiles | pkg-config `blasius` |
| Against the wheel, by name | the full path `blasius.get_library()` (preferred), or `-L<blasius.get_lib_dir()> -lblasius` through the linker-name shim |

The Consumer sets its own rpath to reach libblasius; BLASius never sets it. See
[CONSUMING.md, Build in place](CONSUMING.md#build-in-place) for CMake and
[CONSUMING.md, Consume in meson](CONSUMING.md#consume-in-meson) for pkg-config.

**Keep libblasius out of your wheel.** Repair with `auditwheel repair --exclude
libblasius.so.0.N`, or on macOS `delocate-wheel --exclude libblasius` with
`blasius.get_lib_dir()` on `DYLD_LIBRARY_PATH`. A wheel repaired without `--exclude`
vendors a renamed copy of libblasius. The process then holds two instances, each with its
own configuration and Active providers, and BLASius logs the duplicate-instance Warning
naming both paths. The vendored copy also has no Shipped baseline beside it, so a call
through it finds no provider. The rest of the Consumer-wheel recipe (rpath, build
requirements, scikit-build-core and meson-python) is in
[WHEELS.md, Consumer wheels](WHEELS.md#consumer-wheels).

**`import blasius` first.** A Python Consumer imports `blasius` before it loads its own
extension, and so before its first BLAS call. The import loads the blasius wheel's
libblasius, and the Consumer's extension then matches that copy by SONAME (install name
on macOS). The import also installs the forwarding log sink, sets up the threadpoolctl
controller, and tells provider discovery where installed scipy-openblas wheels are.
Records logged before it go to the C stderr. The import reads no configuration and opens
no provider.

**Check your floors against BLASius's.**

| Floor | BLASius | If the Consumer's is lower |
|---|---|---|
| Wheel platforms | `manylinux_2_28_x86_64`, `manylinux_2_28_aarch64`, `macosx_15_0_arm64` | pip finds no blasius wheel there and builds the sdist ([§4](#4-building-from-source)). macOS x86_64 always builds from source; other platforms fail at configure |
| Python | CPython 3.12 and later (`cp312-abi3`), and free-threaded `cp314t` | the same: no wheel, so a source build |
| C | `<blasius/blasius.h>` is C, and also compiles as C++ | |
| C++ wrapper | `<blasius/blasius.hpp>` needs C++20, and stops with `#error` below it | include `blasius.h` instead |
| CMake | 3.24 for the installed package and for a build in place | `find_package(BLASius)` reports it not found, with the reason |

The C++ wrapper picks its `expected` type per translation unit, so translation units
built with different C++ standards never share a wrapper function. A Consumer whose own
API passes `blasius` types between such units fails to link rather than misbehave
([API_CXX.md](API_CXX.md)).

## 2. Move to the exported names

libblasius exports only `blasius_`-prefixed names (`blasius_cblas_dgemm`, and
`blasius_cblas_dgemm_64` for ILP64). A plain `cblas_dgemm` reference reaches BLASius only
through one of the standard-name libraries; bound straight to a provider instead, it is a
Bypass ([§7](#7-binding-modes)). What changes depends on how the Consumer calls today:

| Consumer today | With BLASius |
|---|---|
| Includes a stock `cblas.h`/`lapacke.h` and calls `cblas_dgemm` | Include `<blasius/blasius.h>` instead: source unchanged, the object references `blasius_cblas_dgemm`. Or keep the stock header and link `BLASius::compat` (pkg-config `blasius-compat`) |
| Calls unsuffixed names with 64-bit integers (`-DMKL_ILP64` style) | Define `BLASIUS_ILP64` before including `blasius.h`, or keep the stock header and link `BLASius::compat64` |
| `linked`: its own prototypes under a prefix macro (`scipy_`) | Set the prefix to `blasius_`. ILP64 names end in `_64` (`blasius_cblas_dgemm_64`), not scipy-openblas64's `64_` |
| `loaded`: `dlsym` of a provider's names | Open libblasius (`blasius.get_library()`) and look up `blasius_LAPACKE_zheev_work`, not `LAPACKE_zheev_work` |
| Objects that can't be recompiled or relinked | Compile with `-include blasius/redirect.h`, or rewrite the object with `objcopy --redefine-syms "${BLASIUS_REDIRECT_SYMS}"` |

The switches and libraries are described in [The switches of `blasius.h`](CONSUMING.md#the-switches-of-blasiush)
and [Linking the standard names](CONSUMING.md#linking-the-standard-names).

- **A name taken with `dlsym` dispatches.** `blasius_LAPACKE_zheev_work` is BLASius's
  stub: it follows a Swap, sends a Gap to the Baseline provider and re-applies the
  requested thread count. `blasius_lookup` instead returns a pointer pinned to the
  provider it found, which doesn't follow a later Swap and skips the per-thread re-apply
  ([API_C.md, Lookups from C](API_C.md#lookups-from-c)).
- **Catch the silent link.** A shared library that references standard names but links
  none of `compat`, `compat64` and `override` links without error, then breaks or binds to
  another BLAS at run time. Under CMake, `blasius_check_names` is attached to every shared
  and module library that links `BLASius::blasius`, and fails the build. Outside CMake,
  link with `-Wl,-z,defs` (not usable for CPython extension modules), or check that
  `nm -D --undefined-only` lists no `cblas_` or `LAPACKE_` name.
- **MKL-style 64-bit indices.** `blasius_int64` is `int64_t`, which is `long` on Linux.
  Code written against MKL's ILP64 headers passes `long long*`: define `BLASIUS_INT64` as
  `long long` before the include, or use the C++ wrapper, whose overloads take either
  spelling.
- **Your own declarations under UBSan.** Declarations a Consumer writes itself reach the
  same ABI, but Clang's `-fsanitize=function` reports every call through a pointer when
  both sides are instrumented. Compile that code with `-fno-sanitize=function`
  ([API_C.md, Declaring the routines yourself](API_C.md#declaring-the-routines-yourself)).
- **`LD_PRELOAD` is configuration now.** With prefixed names, `LD_PRELOAD=<provider> ./app`
  changes nothing on its own: BLASius logs one Warning naming the preloaded object. To take
  the Active provider from the preload, select the `preload` source, for example
  `LD_PRELOAD=libmkl_rt.so.3 BLASIUS_DENSE_ALL_PROVIDER=preload ./app`; the preloaded
  library is then an ordinary provider, and Swap, Gaps and thread control apply. A Consumer
  that links `BLASius::override` instead lets the preload win at zero cost, as a Bypass
  ([CONFIGURATION.md](CONFIGURATION.md#ld_preload)).

## 3. Fortran LAPACK calls

The Fortran names stay as they are: link `BLASius::fortran` for `dgemm_` and `zheev_`, or
call `blasius_dgemm_` and `blasius_zheev_` ([API_FORTRAN.md](API_FORTRAN.md#calling-from-fortran)).

To choose the provider from Fortran as well, or to have the compiler check the calls, use the
[Fortran modules](API_FORTRAN.md#the-fortran-modules).

A Consumer that wants the C interface moves calls such as `cheev_` and `zheev_` to the LAPACKE middle level,
`LAPACKE_cheev_work` and `LAPACKE_zheev_work` (`blasius_LAPACKE_zheev_work` for `dlsym`):

- In `LAPACK_COL_MAJOR` the arrays keep the Fortran layout, so the buffers don't change.
- Scalars pass by value (`jobz`, `uplo`, `n`, `lda`, `lwork`), there are no hidden
  character-length arguments, and `info` is the return value instead of the last argument.
- The workspace query (`lwork = -1`) works the same way. Check the returned `info` before
  reading `work[0]`: an Unserved call returns a BLASius code and leaves `work[0]` untouched
  ([FAILURES.md](FAILURES.md#unserved-routines-and-the-reserved-info-band)).

## 4. Building from source

An installed wheel needs nothing: its Shipped baseline is prebuilt. Until the first release is
published, build the wheel yourself from a checkout ([WHEELS.md](WHEELS.md)). A source build, in
place or from the sdist, builds the Shipped baseline. On Linux its LAPACK is the reference
Fortran source compiled by LLVM Flang, so the build needs `flang` (or `flang-new`) 20 or
newer on `PATH`. Without it, configure fails and names two explicit choices; neither is
made for you:

- `BLASIUS_FORTRAN_COMPILER=gfortran`: the same Fortran LAPACK built with gfortran.
- `BLASIUS_LAPACK_FLAVOUR=C`: OpenBLAS's `C_LAPACK`, which needs no Fortran compiler and
  has known LAPACK defects.

From the sdist, pass them as `-C cmake.define.<NAME>=<value>`. A prebuilt baseline
(`BLASIUS_BASELINE_DIR`) needs no Fortran compiler either. macOS builds `C_LAPACK` by
default. Packages per distribution and the details of each choice:
[BUILDING.md](BUILDING.md) and [WHEELS.md, The sdist](WHEELS.md#the-sdist).

## 5. Versions and pins

At 0.x a minor may break the ABI, and a patch never does. The SONAME carries the minor
(`libblasius.so.0.N`; install name `@rpath/libblasius.0.N.dylib`), so the loader refuses a
Consumer built against a different minor, and BLASius makes no version check at run time.
`blasius_version()` and `blasius.__version__` are for diagnostics.

- **Pin one minor:** `blasius>=0.N.P,<0.(N+1)`, with P the lowest patch you need. The
  CMake package's version check is `SameMinorVersion`
  (`find_package(BLASius 0.N)`), and pkg-config's spelling is
  `version: ['>=0.N', '<0.(N+1)']`.
- **Consumers in one environment move together.** One Python environment holds one
  `blasius`, so two Consumers built against different minors can't be installed together.
  Under pip the mismatch is a resolver conflict at install time, never a crash at run time.
  Co-installed Consumers move to each new minor at the same time.
- **Two CMake-installed minors in one process** both load, as two instances that don't
  share configuration or Swaps, and BLASius logs the duplicate-instance Warning naming both
  paths (event `duplicate_instance` in a log sink). Build in-place Consumers from the same
  minor and the same options ([CONSUMING.md, Build in place](CONSUMING.md#build-in-place)).

## 6. Configuration ownership

The process configuration belongs to the application and the user. A Consumer library
states a preference, at most, and the precedence is: Application override, environment,
config file, Consumer default, Default search ([PROVIDERS.md §1.1](PROVIDERS.md#11-configuration-sources)).
A Consumer that makes no configuration call at all follows the process configuration,
which is often all it needs.

- **Consumer defaults only, at import.** A library uses `blasius_default_<field>`
  (`blasius::default_<field>`, `blasius.default_<field>`), from its import or init code,
  before any BLAS call. A Slot resolves once, at its first call, and a later Consumer
  default never Swaps.
- **Check the status.** `ok`: recorded. `shadowed`: another library's different default
  came first and wins; BLASius logs a Warning naming both, and the user settles it with the
  environment or the config file. `already_resolved`: too late, the Slot has resolved and
  keeps its provider. None of them is an exception in Python.
- **Swap only when the user asks.** `blasius_set_<field>` is the Application override, and
  `blasius_set_provider` after resolution is a Swap for the whole process. A library makes
  either only when its own user explicitly asks for it.
- **Fixed numerics use the named lookup.** For a routine validated against one provider,
  `blasius_lookup_named(&spec, width, routine, &fn)` prepares that provider without
  publishing it and returns a pointer pinned to it for the process lifetime. It doesn't
  follow Swaps and leaves the Active provider alone. A Consumer's own `dlopen` of a provider
  invites Capture and a second copy of its runtimes.
- **Provenance is the debugging tool.** `blasius_explain` (`blasius.explain()` in Python)
  reports each field's value, its source, the calling object, and every request that lost,
  with the reason (`lower_tier`, `conflict`, `late`, `rejected`). `BLASIUS_LOG=info` logs
  the choices as they are made
  ([API_C.md, Configuration from C](API_C.md#configuration-from-c-blasiusblasius_configh)).
- **A pinned provider for tests.** With nothing configured, calls go to the Shipped
  baseline, an OpenBLAS release pinned per BLASius version (`ext/baseline/openblas.pin`).
  Test against it rather than pinning a separate BLAS wheel: run the tests with no
  `BLASIUS_*` provider variables and `BLASIUS_CONFIG` set empty, which reads no config
  file.

## 7. Binding modes

Two things decide how a Consumer's calls travel. The reference kind is fixed when the
Consumer is built: prefixed, `compat`, `compat64`, `override`, or a provider linked
directly. The Binding mode is how BLASius obtains the provider: runtime load, dynamic
link, static link or preload.

- **Bypass.** Standard names bound straight to a provider (a provider ahead of BLASius on
  the link line, or `override` with a preloaded provider) cost nothing, and give up
  everything BLASius does for those calls: a Swap doesn't reach them, a Gap isn't sent to
  the Baseline provider, and the requested thread count isn't re-applied. BLASius reports a
  dynamic Bypass: a Swap still publishes, returns `BLASIUS_STATUS_SWAPPED_WITH_BYPASS`
  (`swapped_with_bypass` in C++ and Python; not a failure) and logs a Warning, and
  `blasius_get_bypasses` lists the Consumers. A static Bypass leaves no trace at run time;
  `blasius_check_names` warns about it at link time
  ([API_C.md, Bypass from C](API_C.md#bypass-from-c)).
- **Static link.** A provider archive linked into the Consumer reaches dispatch through a
  registration object: link `BLASius::static_<preset>_<width>` (for example
  `BLASius::static_openblas_lp64`), and the archive **whole-archive**
  (`$<LINK_LIBRARY:WHOLE_ARCHIVE,…>`). On macOS this is a CMake error ([§10](#10-macos)). Linked normally, every
  routine comes out a Gap, with a Warning. Registration makes the provider available, not
  Active: select it with `provider = <word>`, or make a Consumer default from the
  Consumer's own init code. A shared Consumer links the archive with `--exclude-libs`
  ([STATIC_LINKING.md](STATIC_LINKING.md)).
- **Dynamic link.** A provider in the Consumer's `DT_NEEDED` is adopted when configuration
  names it, and introspection reports Binding mode `dynamic link`.
- **oneMKL ILP64 needs 2022.2.0 or newer.** Older `libmkl_rt` releases have no CBLAS or
  LAPACKE `_64` names, so they can't serve the ILP64 Slot: a configured one falls back to
  the Baseline provider with a Warning, and a Swap to one fails and keeps the old provider.
- **CMake 3.24 or newer**, for `WHOLE_ARCHIVE` among other things
  ([§1](#1-link-libblasius)).

### Beside libblastrampoline or FlexiBLAS

BLASius does the same job as [libblastrampoline](https://github.com/JuliaLinearAlgebra/libblastrampoline)
and [FlexiBLAS](https://www.mpi-magdeburg.mpg.de/projects/flexiblas): use it instead of them,
or next to them. It is not a backend for FlexiBLAS.

**The guarantee.** A process may hold BLASius and either of them, as when your Consumer is
imported into a Python whose NumPy uses FlexiBLAS. Then, at both index widths:

- calls to the prefixed names (`blasius_cblas_dgemm`, `blasius_dgemm_`) go to BLASius's Active
  provider, and calls to the standard names (`cblas_dgemm`, `dgemm_`) go to the other library;
- a Swap changes nothing for the other library, and choosing another provider there changes
  nothing for BLASius;
- it does not matter which was loaded first, or whether the other library was opened with
  `RTLD_GLOBAL` or `RTLD_LOCAL`.

No setting is needed. It holds because `libblasius` exports no standard name, and because it
rebinds each provider so that the provider's own inner calls cannot be taken by the other
library ([PROVIDERS.md §1.3](PROVIDERS.md#13-what-blasius-rebinds-for-a-provider-linux)).

**Its limits:**

- **`BLASius::override` is outside it.** That library defines the standard names too, so the
  loader's order decides which of the two a call reaches.
- **One library file is one library.** If both sides use the same file, such as the system's
  `libopenblas.so.0`, the process holds one copy of it. Calls still go where they should, but the
  thread count is shared: a count requested from BLASius applies to the other side's calls too.
- **Don't make a circle.** If the other library is BLASius's provider, BLASius must not be the
  other library's provider: the first call would go round until the stack runs out.
- **Tested on Linux x86_64**, with libblastrampoline 5.16.0 and FlexiBLAS 3.5.0
  ([DEVELOPMENT.md](DEVELOPMENT.md#coexistence-tests) has the commands).

## 8. Threads and OpenMP

With no count requested, BLASius calls no thread setter: each provider's own default and
environment variables (`OMP_NUM_THREADS`, `OPENBLAS_NUM_THREADS`, `MKL_NUM_THREADS`, ...)
stay in charge. A requested count (`blasius_set_num_threads`, `threads`,
`BLASIUS_THREADS`) is delivered on every thread that calls through BLASius. The endpoint
and its statuses are in [CONFIGURATION.md](CONFIGURATION.md#thread-control).

**Calls from inside the Consumer's own OpenMP region:**

| Provider's runtime | What happens |
|---|---|
| The same OpenMP runtime as the Consumer | One thread per caller, with nesting off (the default). Safe |
| A different OpenMP runtime | P×N threads: P callers, each with a team of N. A requested count brings N down |
| OpenBLAS pthreads | No oversubscription, but the callers queue on one pool |

**`fork()`.** BLASius guarantees only that the requested count is re-applied in the child.
Whether the provider's pool works there depends on its runtime:

| After the pool has started | Child |
|---|---|
| OpenBLAS pthreads, MKL INTEL layer, AOCL-BLAS | works, count kept |
| LLVM `libomp`, Intel `libiomp5` | works, count reset to the default (BLASius re-applies a requested one) |
| `libgomp`, OpenBLAS OpenMP on `libgomp`, MKL GNU layer | **hangs** |
| OpenBLAS OpenMP 0.3.34 on `libomp` | crashes (SIGSEGV) |
| MKL TBB layer | works on 1 thread |

Fork before the first threaded call, which works for every family, or start workers with
`spawn`.

**Counts.**

- `threads = 0` (`blasius_set_num_threads(0)`, `BLASIUS_THREADS=0`) means the physical
  cores in the process's CPU affinity mask, worked out when it is applied.
- Accelerate has an on/off switch, not a count: N = 1 is single-threaded and N > 1 means
  "Accelerate's choice".
- threadpoolctl lists an MKL that BLASius opened twice, as `mkl` and as `blasius`.
  `threadpool_limits` sets both to the same N ([CONFIGURATION.md, threadpoolctl](CONFIGURATION.md#threadpoolctl)).

**One count shared with the Consumer.** An OpenMP runtime keeps one thread count per
thread, shared by everything on that thread that runs on it. When the provider is served by
the Consumer's own runtime, a requested count goes both ways:

- BLASius sets the count and leaves it, so it also sizes the Consumer's later
  `#pragma omp parallel` regions on that thread.
- The Consumer's own `omp_set_num_threads` overrides BLASius's count until the next set,
  Swap or `fork()`.
- A GCC-built provider under a Consumer on LLVM `libomp` counts as the same runtime,
  because `libomp` serves the provider's `GOMP_*` calls. `blasius_get_slot_info` reports
  the runtime that serves each Slot (`serving_runtime`).
- With no count requested, none of this happens, and `OMP_NUM_THREADS` stays in charge.

BLASius doesn't save and restore the Consumer's count around each call: the OpenMP runtime
itself spends about 0.3 ms per team-size change on `libgomp`, and every call where the two
counts differed would pay it.

**Runtimes that can't share a process.** LLVM `libomp` and Intel `libiomp5` share one ABI,
and two different such runtimes that both start abort the process (`OMP: Error #15`). The
case Consumers meet is AMD's AOCL binaries, which bring their own `libomp`, beside MKL's
INTEL threading layer, which brings `libiomp5`. BLASius refuses a Swap or named lookup that
would start the second one with `BLASIUS_STATUS_REFUSED_OPENMP_FAMILY` and keeps the old
provider, and `auto` skips such a candidate; `KMP_DUPLICATE_LIB_OK` changes nothing. AOCL opened after MKL INTEL runs on `libiomp5` and is accepted. To use
both, take a GCC-built AOCL (it runs on `libgomp`) or MKL's GNU layer
(`MKL_THREADING_LAYER=GNU`): `libgomp` beside one LLVM-family runtime is fine.

## 9. AMD AOCL and short-lived threads

AMD's AOCL binaries run on their own LLVM `libomp`, which has a use-after-free in its task
allocator. It needs three things at once:

- a provider on LLVM `libomp`, such as AMD's AOCL binaries;
- a routine that creates OpenMP tasks;
- a calling thread that exits while other threads are still calling such routines.

It happens with or without BLASius. tcmalloc can hide it in some workloads, and an ASan
build doesn't catch it: a pass under either is no evidence of safety.
[PROVIDERS.md §5.1](PROVIDERS.md#51-aocl-and-calling-threads-that-exit) explains the cause.

**Which routines.** In AOCL 5.3 the task-creating code sits under `dsyev` and the other
double-precision symmetric eigensolvers that reduce through `dsytrd`, under the two-stage
eigensolvers (`?syev_2stage`, `?heev_2stage` and the rest of the `_2stage` family, through
`?sytrd_sb2st` and `?hetrd_hb2st`), and in a tiled Cholesky family (`omp_dpotrf`). AOCL-BLAS
creates no tasks. The list comes from AOCL's BSD-3-Clause sources (`amd/libflame` and
`amd/blis` at tag 5.3.2); of these routines only `dsyev` has been run.

**What to do,** in order of preference:

1. Keep the threads that call BLAS alive (a pool, not a thread per call).
2. Use a GCC-built AOCL, which runs on `libgomp`, with no LLVM `libomp` preloaded.
3. Set `KMP_TASKING=0` in the environment before the LLVM runtime first starts. The
   Consumer sets it; BLASius never does. It is undocumented, it makes tasks run serially
   in the thread that creates them, and it applies to every LLVM-family runtime in the
   process that starts later, the Consumer's own included. Its cost on `dsyev` hasn't been
   measured. `OMP_NUM_THREADS=1` also avoids the crash.

## 10. macOS

**Tested on Apple Silicon:** each release runs the default test suite on GitHub's macOS 15 arm64
machines, with the Shipped baseline and with Accelerate. OpenBLAS from Homebrew, scipy-openblas and
the Fortran modules were not part of that run.

**Intel Macs build from source and are no longer tested.** Release 0.1.0 passed the same suite on
one. The measurements below that name the Intel Mac come from macOS 15.8.5 on a Core i5-8259U.
Those that name the arm64 runners come from standalone probes, not from BLASius.

It needs macOS 15 or later for Accelerate. No Fortran compiler is needed: the Shipped
baseline uses OpenBLAS's C translation of LAPACK there.

The Shipped baseline and Accelerate serve both index widths, by the C and the Fortran names. The
[Fortran modules](API_FORTRAN.md#the-fortran-modules), the standard-name libraries, the C++ wrapper
and the `blasius` command work as on Linux.

Not available on macOS:

| What | Use instead |
|---|---|
| The drop-in libraries ([DROP_IN.md](DROP_IN.md), [DROP_IN_SYSTEM.md](DROP_IN_SYSTEM.md)), which are written for ELF | Link libblasius ([§1](#1-link-libblasius)) |
| oneMKL, AOCL and netlib, which BLASius supports on Linux only | Accelerate, or Homebrew's OpenBLAS |
| Static link of a provider, and static pin archives: both are CMake errors | A provider loaded at run time; a shared pin library |
| The `objcopy` map for compiled objects, which has ELF names only | Compile with `-include blasius/redirect.h` |
| The `global` preload source | The `named` one, which reads `DYLD_INSERT_LIBRARIES` |
| A bare library name in `lib=` | A provider word, or `path=`: macOS also looks for a bare name in the working directory |
| `blasius_scan_bypasses()` | `blasius_get_bypasses()` |

- **The first call after an install is slow.** macOS scans each new library for malware when
  it is first loaded. That took 11 s for one width of the Shipped baseline (64 MB) on the
  Intel Mac, once per file; later loads take milliseconds. To take it at a time you choose,
  run `blasius info` once after the install.
- **Raise the stack of threads that call scipy-openblas.** On the arm64 runners
  scipy-openblas crashes (SIGBUS) when called from a thread with macOS's default 512 KiB secondary-thread stack, even with
  no other library loaded, and passes with 16 MiB. Homebrew OpenBLAS is fine at 512 KiB,
  and so is the Shipped baseline for `dgemm` and `dgetrf` on the Intel Mac.
  A Consumer that calls BLAS from its own threads while scipy-openblas serves them gives
  those threads a bigger stack (`pthread_attr_setstacksize`, or `threading.stack_size()`
  in Python).
- **Accelerate's legacy CBLAS is already in global scope.** In every measured Python
  except conda-forge's, `dlsym(RTLD_DEFAULT, "cblas_ddot")` resolves before any import, to
  Accelerate's legacy `libBLAS.dylib`. So the `global` preload source isn't offered on
  macOS (`BLASIUS_PRELOAD_SOURCES` refuses it), and a standard name left for a flat lookup
  at run time, as `-undefined dynamic_lookup` leaves it, can bind to Accelerate instead of
  BLASius. On the Intel Mac that happened even in a process that never linked
  Accelerate. Link libblasius ([§1](#1-link-libblasius)) and use prefixed names or
  `BLASius::compat` ([§2](#2-move-to-the-exported-names)).
