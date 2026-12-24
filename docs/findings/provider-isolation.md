<!-- SPDX-License-Identifier: Apache-2.0 -->
# Provider symbol isolation in one process

## Question

A provider opened with `dlopen(RTLD_LOCAL)` keeps its own symbols out of global scope. On glibc, though, its own by-name references still search global scope first, so any same-named definition that is already global wins. Two cases matter:

- **Stub capture.** A C or C++ Consumer that links a library exporting plain CBLAS/LAPACKE names puts them all in global scope. A plain-named provider's internal call (`LAPACKE_dgeqrf` calling `LAPACKE_dgeqrf_work`) then lands on that library instead of on the provider's own copy. For a plain-named ILP64 provider this reaches the LP64 surface with 64-bit arguments.
- **Cross-provider capture.** Builds that export internal names (scipy-openblas exports `dlarf1f_`, kernels and `gotoblas_init`) bind into another copy of the same library already in global scope, for example one a Python wheel loaded `RTLD_GLOBAL`.

Which loading technique keeps each provider's calls inside that provider, on glibc, without breaking preloaded allocators or sanitizers?

## System

- x86_64, AMD Zen 3, 8 physical cores. glibc 2.44, GCC 16.2, Clang 23.1.
- aarch64 emulated with `qemu-aarch64-static`, running a distribution's aarch64 glibc user space and its packaged OpenBLAS and LAPACKE. No aarch64 hardware.
- Providers on x86_64: system OpenBLAS 0.3.34 in both widths (LP64 `libopenblas.so.0`, ILP64 `libopenblas_64.so.0`, plain names in both); the scipy-openblas32 and scipy-openblas64 copies bundled in the SciPy 1.18.0 and NumPy 2.5.1 wheels (`scipy_` prefix, `64_` suffix for ILP64); MKL 2026.1.0 `libmkl_rt.so.3` from the PyPI `mkl` wheel, on its GNU, INTEL and SEQUENTIAL threading layers, LP64 and `_64` ILP64 names; AOCL 5.3 LP64 (`libflame` and `libblis` from AMD's `aoclda` 5.3 wheel).
- Providers on aarch64: the scipy-openblas32/64 manylinux aarch64 wheels, and the distribution's OpenBLAS (both widths) and LAPACKE (both widths).
- Allocators: glibc, gperftools `tcmalloc_minimal`, mimalloc built from source, and jemalloc on aarch64 only. Sanitizers: GCC ASan and TSan; MSan checked for the load-time abort only.

## Method

A C harness loads one or more providers and runs verified work against each:

1. Optionally `dlopen` other libraries `RTLD_NOW | RTLD_GLOBAL` first, to put names in global scope.
2. Open each provider in one of three modes: `RTLD_NOW | RTLD_LOCAL`; the same plus `RTLD_DEEPBIND`; or `RTLD_NOW | RTLD_LOCAL` followed by targeted rebinding (below).
3. Look up each routine with `dlsym` on the provider's handle, applying its prefix and suffix, and run `cblas_dgemm`, `LAPACKE_dgeqrf`, `LAPACKE_dgesv`, `LAPACKE_dsyev`, `LAPACKE_dgesdd` and `LAPACKE_zheev` at n = 300 (x86_64) or n = 100 (qemu), each checked against an independent residual (`A'A - R'R` for QR, `Ax - b` for the solve, and so on). The work is compiled twice, with `int` and `int64_t` indices, so a wrong-width bind shows as a wrong answer. Several caller threads run at once, and with several providers each caller rotates across them, as a Swap would.
4. Report `PASS` or `WRONG` with the worst residual, plus the number of relocations walked and changed, the load time, and whether the provider's `malloc`/`free` slots point at the preloaded allocator.

Two global-scope intruders were generated:

- **Stub names:** a shared library defining every CBLAS and LAPACKE name BLASius dispatches, plain and `_64`, built from the generated `.inc` routine tables. Each function prints `INTRUDED <name>` and exits, so any captured call is visible.
- **All names:** a library defining every function and data name the provider exports, minus the C and OpenMP runtimes' names. A synthetic worst case.

The cases: each provider clean and with the stub names global, under each allocator and each mode; each OpenBLAS with another OpenBLAS copy (or the other scipy-openblas width) global; MKL with and without priming; several providers rotating with the stub names global; and ASan and TSan builds of the harness. A crash or abort counts as a result: core dumps are disabled and the exit code is recorded.

**Targeted rebinding**, as prototyped: after `dlopen(RTLD_NOW | RTLD_LOCAL)`, walk the `JUMP_SLOT`, `GLOB_DAT` and `ABS64` relocations of every object that load brought in, except libc, libm, libgcc_s, libstdc++ and OpenMP runtimes. Repoint an entry when it resolves outside the provider's objects and one of them defines the name. Unresolved lazy slots in objects the provider opened itself are included. TLS relocations are reported, never changed. RELRO pages are made writable for the rewrite and restored. Two per-provider hooks cover what happens outside that window:

- **Init** (OpenBLAS: `gotoblas_init`): called after rebinding, because constructors run inside `dlopen`, before rebinding.
- **Prime** (MKL: one `cblas_ddot` of length 1): called before rebinding, because `libmkl_rt` loads its interface and threading layers lazily on the first call and makes them global.

The x86_64 rows were measured, then rerun a week later with a rebuilt harness on glibc, tcmalloc and mimalloc. The rerun reproduced every x86_64 result below. The aarch64 rows were not rerun.

## Results

| | `RTLD_LOCAL` | `RTLD_DEEPBIND` | Targeted rebinding |
|---|---|---|---|
| Stub names global; plain OpenBLAS, AOCL, distribution LAPACKE | **captured** | clean | clean |
| Stub names global; MKL, every threading layer, both widths | **captured** | **captured**: MKL opens its own layers | clean with the prime hook |
| ILP64 OpenBLAS global; scipy-openblas32 provider | **wrong results** (x86_64), **crash** (aarch64) | clean | clean |
| Second OpenBLAS copy global; plain OpenBLAS provider | **crash** | clean | **crash** without the init hook, clean with it |
| tcmalloc, jemalloc or mimalloc preloaded | works | **aborts at exit** (`munmap_chunk(): invalid pointer`, `free(): invalid size`) | works |
| Provider `malloc`/`free` slots reach the preloaded allocator | all | **none** | all |
| ASan, TSan, MSan | works | **process aborts at load** | works |
| Same dependency SONAME in two widths (AOCL-shaped) | cross-binds | cross-binds | cross-binds |

- **Why `DEEPBIND` breaks allocators.** Deep binding redirects the provider's `malloc` and `free` to glibc's copies, while libc's own internals (`strdup`, `asprintf`, `getcwd(NULL, 0)`) still call the preloaded allocator. Memory then crosses allocators with no Consumer code involved. A fixture provider doing `strdup` then `free` aborted under tcmalloc and under a strict test allocator, and every OpenBLAS build aborted at exit under tcmalloc and mimalloc (16 of 16 in the rerun).
- **Init hook.** With a second OpenBLAS global, the provider's constructor initialises the other copy and the provider crashes on first use (`rc=139`). Calling its own guarded `gotoblas_init` after rebinding fixed every case: 15 of 15 on x86_64 and 24 of 24 on aarch64, across the allocators.
- **Prime hook.** Unprimed, MKL is still captured after rebinding. Primed: 18 of 18 (three threading layers, two widths, three allocators), plus ASan and TSan. `mkl_get_max_threads` alone does not load the layers.
- **`dlmopen`** also isolates, including the same-SONAME case, but each namespace costs its own libc, about 4.3 MB of RSS and a thread pool. It stopped at 13 namespaces (`cannot allocate memory in static TLS block`), and a preloaded OpenMP runtime must be loaded into each namespace.
- **Rebinding counts on x86_64.** Clean OpenBLAS: 0 entries changed. With the stub names global: 1205. With an ILP64 OpenBLAS global: 1195. With an all-names intruder: 2745 to 3527. Data relocations needed rebinding only against a real second OpenBLAS (11 to 28).
- Under `RTLD_LOCAL`, scipy-openblas32 made 881 cross-library binds into an ILP64 OpenBLAS in global scope, mostly kernels.
- MKL puts `cblas_dgemm`, `dgemm_` and `mkl_serv_*` in global scope after its first call, even when opened `RTLD_LOCAL`. `libmkl_rt` exports `_64` names (`cblas_dgemm_64`, `LAPACKE_dgesv_64`) beside the plain ones, so one library serves both widths.
- The scipy-openblas64 build bundled with NumPy on x86_64 exports 6218 names without the `scipy_` prefix.
- **Load cost of this prototype.** 4 to 9 ms per provider before it handled lazy slots. With lazy slots, an uncached `dlsym`/`dladdr` per relocation pushed it to 0.2 to 1.9 s per provider, about 12 s for MKL, and 2 to 7 s under qemu. In the rebuilt harness, which skips `dladdr` for slots that already point into their own object: clean OpenBLAS 0.3 ms, OpenBLAS with the stub names about 90 ms, primed MKL about 12.1 s. A hash-table walker that brings these under 50 ms is in [Targeted rebinding gates](rebinding-gates.md).
- Under TSan, rebinding and plain `RTLD_LOCAL` both produce warnings from the uninstrumented providers (252 and 254), and TSan exits with code 66 on them.
- **Sanitizer detection**, if ever needed: `dlsym(RTLD_DEFAULT, "__sanitizer_print_stack_trace")` is non-null under ASan, TSan and MSan (GCC and Clang) and null under UBSan alone.

## Conclusion

`RTLD_LOCAL` alone does not isolate a plain-named provider on glibc: both stub capture and cross-provider capture happen, with wrong results or crashes. `RTLD_DEEPBIND` isolates, but it breaks preloaded allocators and every sanitizer, and it still misses MKL's self-loaded layers. `dlmopen` isolates at a per-namespace cost that caps the number of providers. Targeted rebinding after an `RTLD_LOCAL` load isolates every measured provider, keeps allocators and sanitizers working, and needs two per-provider hooks: an init hook for OpenBLAS and a prime hook for MKL. Two libraries with the same dependency SONAME in two widths cross-bind under every technique, so that combination has to be refused.

## Limits

- **The constructor window.** Constructors run inside `dlopen`, before rebinding. A provider with no init hook whose constructor binds to another copy still crashes.
- **TLS relocations are not rebound.** Only the synthetic all-names intruder hit this (an AOCL `fla_isa_init` segfault).
- **aarch64 under qemu only.** scipy-openblas returned wrong results on aarch64 under qemu in every load mode until `OPENBLAS_CORETYPE` was forced (ARMV8, NEOVERSEN1 and CORTEXA72 all pass). Whether real hardware needs this is unknown.
- **Not tested:** real aarch64 hardware, [ArmPL](armpl-provider.md), AOCL ILP64 (the `aoclda` wheel is LP64 only), jemalloc on x86_64, a real BLASius library as the source of the stub names, and macOS.
- The tables come from the first run, whose raw logs were not kept. A rerun with a rebuilt harness reproduced them on x86_64.
- AOCL rotating with OpenBLAS under 8 callers segfaulted inside AOCL's bundled LLVM `libomp` in 2 to 4 of 5 runs, including under plain `RTLD_LOCAL`. That crash is unrelated to isolation; it is in [AOCL and the LLVM `libomp` thread-exit crash](aocl-libomp-crash.md).

## Used by

- [ADR 0001: targeted rebinding for provider isolation](../adr/0001-targeted-rebinding-for-provider-isolation.md)
- [Architecture](../ARCHITECTURE.md), the Swap prepare steps (prime, rebind, init after `open`)
- [Loading and isolating providers](../internals/loader.md)
