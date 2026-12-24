<!-- SPDX-License-Identifier: Apache-2.0 -->
# Exported names: plain or prefixed

## Question

Should `libblasius` export the standard CBLAS/LAPACKE names (`cblas_dgemm`), prefixed names (`blasius_cblas_dgemm`), or both, and where should the standard names live? Prefixed calls must work, and three capabilities must stay possible beside them:

1. **Preload override.** `LD_PRELOAD=<plain-named provider>` overriding BLASius, enabled by configuration.
2. **Stock-header objects.** Objects compiled against a stock `cblas.h` or `lapacke.h` link against BLASius unchanged.
3. **Link-time replacement.** A plain-named provider on the link line replaces BLASius at zero dispatch cost.

Each placement of the plain names was measured for what it delivers and for its exposure to Capture in each direction.

## System

- Linux x86_64, AMD Zen 3, 8 physical cores. glibc 2.44, GCC 16.2.1, Clang 23.1.1, GNU ld 2.47, LLD 23.1.1.
- Providers: MKL 2026.1 `libmkl_rt.so.3` (PyPI `mkl` wheel); system OpenBLAS 0.3.34 in both widths (the ILP64 build exports plain, unsuffixed names); the scipy-openblas32/64 copies bundled in the SciPy 1.18.0 and NumPy 2.5.1 wheels.
- Allocators and sanitizers: glibc, gperftools `tcmalloc`, ASan.
- Python flow: CPython 3.14.7 with NumPy 2.5.1 and SciPy 1.18.0.

## Method

Every case used a stand-in for `libblasius`, not the library itself:

- **Stand-in `libblasius`.** 5250 prefixed stubs generated from BLASius's routine tables (`blasius_cblas_dgemm` for LP64, `blasius_cblas_dgemm_64` for ILP64), dispatching through one atomic pointer per width to an immutable table, as a Swap would publish. It resolves the Active provider three ways: `@global` (`dlsym(RTLD_DEFAULT)`, skipping BLASius's own objects), `@preload` (only the objects named in `LD_PRELOAD`, each reached with `dlopen(entry, RTLD_NOLOAD)` then `dlsym` on that handle), and `@next` (`dlsym(RTLD_NEXT)`). It logs a Warning when a preloaded object defines dense names and the preload source is off.
- **Static trampolines.** One archive member per routine, each a hidden weak symbol `cblas_dgemm` that jumps to `blasius_cblas_dgemm`. Linked into the Consumer, so its plain references are settled at static link time. (Shipped as `libblasius_compat`.)
- **Shared forwarders.** A shared library of 5250 weak forwarders, each a single jump to the prefixed stub, so the loader binds a Consumer's plain references by scope order. Built with and without `-fno-plt`. (Shipped as `libblasius_override`.)
- **A library with both name sets**, prefixed and plain, as the "export everything" candidate.
- **Prototype header.** Expands the same tables into declarations, with asm labels mapping `cblas_dgemm` onto `blasius_cblas_dgemm` by default, plus modes for plain names only, prefixed names only (to share a translation unit with a stock header), object-like macros where asm labels don't exist, and a generated `#pragma redefine_extname` redirect header.
- **Self-checking Consumer.** Calls `cblas_dgemm`, `cblas_ddot`, `LAPACKE_dgesv` and `LAPACKE_dgetrf` in both widths (eight routines) and checks every result, so a call that lands on the wrong width prints `WRONG`. Built against the prototype header, or against the system's stock `cblas.h` and `lapacke.h` (with the `_64` routines declared by hand). An option adds an address-taken reference, which becomes a data relocation.
- **Slot reader and scanner.** Reads where each of a loaded object's plain relocation slots points (`dladdr` on the slot's value), and a read-only scan over every loaded object with a `DT_NEEDED` on a BLASius library. A rewrite variant repoints captured slots at the prefixed stubs, lifting RELRO with `mprotect`.

Fifty-seven scenarios were driven as executables and in the Python flow (`import` then `ctypes` load `RTLD_LOCAL`, as the BLASius Python package loads `libblasius`). They covered: each preload source with MKL, LP64 OpenBLAS and ILP64 OpenBLAS preloaded; plain-name Consumers on each plain product with a preload and with MKL's layers already promoted to global scope; stub capture, counted from `LD_DEBUG=bindings` as the distinct symbols bound from a provider object to a BLASius object; and link-time cells with a provider at each position on the link line. The header modes were compiled with GCC and Clang, as C11 and as C++20, and the objects' undefined references read back with `nm`. Each link line ran under bfd and lld, with and without `-z defs`.

**Call overhead.** One physical core, a single-threaded provider, 10⁸ calls × 5 repeats per process, 7 separate processes per row (a different load address shifts a path by about one cycle, so one process is not enough). Each row reports the median over processes of each process's best repeat. Providers: a no-op `ddot` and system OpenBLAS.

## Results

### Stub capture follows BLASius's plain names into global scope

| Shape | BLASius plain names in global scope? | Provider symbols bound to BLASius | LP64 OpenBLAS + plain ILP64 OpenBLAS |
|---|---|---|---|
| Prefixed only, executable | no | 0 | all correct |
| Static trampolines, executable | no (hidden) | 0 | all correct |
| Shared forwarders, executable | **yes** | **1205** per OpenBLAS | `LAPACKE_dgesv_64`, `LAPACKE_dgetrf_64` **WRONG** |
| Both name sets in one library, executable | **yes** | **1205** per OpenBLAS | the same two **WRONG** |
| Shared forwarders + targeted rebinding | yes | 1205 at load, then rebound | all correct |
| Python flow, forwarders or both-sets library (`RTLD_LOCAL`) | no | 0 | all correct |
| Shared forwarders, MKL both widths | yes | 5 (`LAPACKE_dgesv_work`, …) | all correct, but the calls re-enter dispatch |
| Prefixed only, MKL | no | 0 | all correct |

### A plain-name Consumer is bound by the loader, not by configuration

A Consumer object with a dynamic reference to plain `cblas_dgemm` is bound by glibc to the first definition in scope order. A preload is first.

- A stock-header executable on the shared forwarders, with OpenBLAS preloaded and the preload source off: all 4 LP64 calls **bypass BLASius**; the scan reports 4 slots bound to `libopenblas.so.0`.
- The same executable on the static trampolines: all 8 calls go through BLASius; the executable holds no relocation against a plain name at all. With the preload source on, all 8 still go through BLASius, and the LP64 ones are served by the preloaded OpenBLAS.
- Python flow, MKL's layers promoted to global scope first, then a Consumer loads: on the trampolines it stays on BLASius; on the forwarders it is **captured** by `libmkl_intel_lp64.so.3`.

### The preload source, with prefixed Consumers

- **MKL preloaded**, both widths from the source (`_64` names for ILP64): all eight routines correct through BLASius, served by `libmkl_rt.so.3`, in an executable and in the Python flow.
- **LP64 OpenBLAS preloaded**: LP64 from the preload; OpenBLAS has no `_64` names, so each ILP64 routine is a Gap and goes to the baseline. All correct.
- **ILP64 OpenBLAS (plain names) preloaded and taken as the LP64 source**: `LAPACKE_dgesv` and `LAPACKE_dgetrf` **WRONG** (`cblas_dgemm` right by accident of the calling convention). Taken as the ILP64 source with an empty suffix: all correct. **The names cannot tell the width**; it must come from configuration or a preset matched on the defining object (`dladdr` names `libopenblas_64.so.0` or `libmkl_rt.so.3`).
- **`@global` against `@preload`**, with no preload but a third party's MKL already promoted to global scope: `@global` dispatches to `libmkl_intel_lp64.so.3`, which nobody configured; `@preload` finds nothing and every routine is a Gap.
- With the shared forwarders in global scope, `dlsym(RTLD_DEFAULT, "cblas_dgemm")` returns BLASius's own forwarder. Taken as a provider, it would call itself without end; the stand-in recognises its own objects by comparing `dladdr` results.
- **`@next` is not found**, in an executable or in the Python flow. `RTLD_NEXT` searches after the calling object, and preloaded objects come before everything except the executable (`ld.so(8)`, `dlsym(3)`).
- Source off, OpenBLAS preloaded, MKL configured by path: the Consumer stays on BLASius and MKL, and one Warning names the preload.
- An allocator in `LD_PRELOAD` (tcmalloc) is skipped, because it defines no dense name. Under tcmalloc and ASan, results are correct and no binding changes.

### A preload captures other plain-named providers

A preloaded plain-named provider is first in global scope, so every other plain-named provider loaded by path binds its own internal calls to it.

| Preload | Other provider, by path | Result |
|---|---|---|
| OpenBLAS LP64 | plain ILP64 OpenBLAS | `LAPACKE_dgesv_64` **WRONG**; correct with targeted rebinding and the init hook |
| OpenBLAS ILP64 | plain LP64 OpenBLAS | `LAPACKE_dgesv` **WRONG**; correct with rebinding |
| OpenBLAS ILP64 | MKL (LP64) | `LAPACKE_dgesv` **WRONG** (rebinding not run for this row) |
| either | a prefixed provider (scipy-openblas) | correct without rebinding |
| OpenBLAS LP64 | MKL for ILP64 (`_64` names) | correct |

### Consumer-slot rewriting

Rewriting a captured Consumer's relocation slots to point at the prefixed stubs works mechanically: from a library constructor in lazy-binding PIE, `-z now` full-RELRO and non-PIE executables (8 slots each, `mprotect` on RELRO never failed), for an address-taken data relocation, and for a Consumer captured by MKL's promoted layers. Its limits are structural:

- In the Python flow, a Consumer that loads after the pass stays captured; nothing notifies BLASius of a later `dlopen` short of `LD_AUDIT`, which must be set before the process starts.
- It writes loader-owned memory in objects BLASius did not load, would fail on a system that seals RELRO, races with a thread mid-call through the slot, and cannot repair pointers already copied out of a slot.

The **read-only scan** is cheap. In CPython with NumPy and SciPy loaded (84 objects) it took 14 to 16 µs to find no Consumer, and 0.55 to 0.65 ms to walk all 63,351 relocations of every object. With two Consumers present: 59 to 91 µs. The first pass adds about 0.6 ms to build the name table.

### Link-time cells

A stock-header executable with a plain-named provider on its own link line:

| Link line | LP64 plain references bind to | `_64` references |
|---|---|---|
| OpenBLAS, `libblasius` (prefixed only) | **OpenBLAS, bypass** | none in this Consumer |
| OpenBLAS, trampolines, `libblasius` | **OpenBLAS, bypass** | BLASius, through trampolines |
| trampolines, OpenBLAS, `libblasius` | BLASius | BLASius |
| OpenBLAS, shared forwarders | **OpenBLAS, bypass** | BLASius, through forwarders |
| shared forwarders, OpenBLAS | BLASius | BLASius |
| plain-names header mode; OpenBLAS, `libblasius` | **OpenBLAS, bypass** | none |

- Link order decides. Zero-cost replacement does not need BLASius to export plain names at all.
- With a static stand-in provider, the provider archive first gave the provider and trampolines first gave BLASius. With both forced in whole, **weak trampolines yielded to the provider's strong definitions; strong trampolines were rejected** as multiple definitions.
- `--defsym cblas_dgemm=blasius_cblas_dgemm` cannot alias onto a shared-library symbol (GNU ld: "unresolvable symbol"; lld: "symbol not found").

### Headers

All four compiler and language combinations agree unless noted.

| Mode | Object references |
|---|---|
| Default: asm labels | prefixed only, both widths, including an address-taken reference |
| Plain-names mode | plain only |
| Prefixed-only mode, with a stock OpenBLAS or netlib header in the same translation unit, either order | compiles; the prefixed spellings reference prefixed names, the stock declarations plain names |
| Default mode with a stock header in the same translation unit | **error**: conflicting types (`int` against `enum CBLAS_ORDER` parameters) |
| Object-like macros instead of asm labels | prefixed only |
| Macros, then a stock header | **error**: the macros rename the stock declarations into conflicting ones |
| Stock headers only, with a generated `#pragma redefine_extname` header force-included first | prefixed only; source and stock header untouched |
| The same pragmas placed after the stock declarations | works in GCC C and in Clang; **g++ leaves the references plain** |
| Default with `-flto`, or with `-pedantic` | prefixed only, no warnings |
| Mach-O objects, cross-compiled with Clang (nothing linked or run) | `_blasius_cblas_dgemm`: the asm label built from `__USER_LABEL_PREFIX__` carries the underscore |

- Including the full header (10,500 declarations) cost 0.21 to 0.30 s per translation unit.
- `#pragma redefine_extname` on a Mach-O object produced `blasius_cblas_ddot` with **no** leading underscore, so a Mach-O redirect header has to spell the underscore itself.
- ILP64 integers spelled `long long` make gcc 16 reject, in C, a caller that passes `int64_t*` pivots (`long` on Linux) as an incompatible pointer. The ABI is identical; only the spelling differs.

### A stock-header object linked only against the prefixed library

| Link | bfd | lld |
|---|---|---|
| `-shared` | **links** | **links** |
| `-shared -Wl,-z,defs` or `-Wl,--no-undefined` | rejected, 8 undefined references | rejected |
| executable | rejected | rejected |

At run time the silently linked object fails to load under `RTLD_NOW`, dies at its first call under `RTLD_LAZY`, or binds to MKL without a word once MKL is in global scope.

- `-z defs` rejects every CPython extension module, whose interpreter symbols are undefined by design, so a package cannot impose it.
- Comparing an object's undefined symbols with the 5250 plain names works for every Consumer: it flagged the silently linked object and the forwarder Consumer (8 each) and passed the prefixed, trampoline and extension-module Consumers (0).
- `objcopy --redefine-syms` and `llvm-objcopy --redefine-syms` with a generated 5250-line map moved an already compiled object's 8 plain references onto prefixed names. The result linked with `-z defs` and stayed on BLASius after MKL's layers were promoted.

### Call overhead, ns per call

| Path | no-op `ddot` | OpenBLAS `ddot` n=1 | OpenBLAS `ddot` n=8 | OpenBLAS `dgemm` 4×4 |
|---|---|---|---|---|
| direct (bound to the provider) | 3.55 | 6.52 | 8.58 | 71.0 |
| prefixed stub | 3.85 | 6.82 | 8.88 | 73.7 |
| static trampoline → stub | 4.14 | 7.11 | 9.18 | 73.7 |
| shared forwarder → stub | 4.44 | 7.41 | 9.48 | 73.9 |
| shared forwarder built `-fno-plt` → stub | 4.14 | 7.12 | 9.18 | 73.5 |
| forwarder, slot rewritten → stub | 3.55 | 6.81 | 8.89 | 73.3 |

- Each name-path hop costs 0.2 to 0.3 ns over the prefixed stub: a trampoline is one hop, a shared forwarder two, or one when built `-fno-plt`.
- Dispatch adds 0.3 ns over a direct call for `ddot`, and 1.3 ns for the 14-argument `dgemm` against the no-op provider (3.25 → 4.54 ns). The stand-in's stubs only load the table pointer and jump; those of the shipped `libblasius` also check the per-thread thread-count generation, so its dispatch costs more. [Known limitations](../FAILURES.md#known-limitations) has the figure for the library.
- The spread between processes was at most 0.06 ns for the OpenBLAS `ddot` rows; for OpenBLAS `dgemm` 4×4 it was up to about 4 ns, which hides the forwarder cost.

### Packaging sizes

The forwarder library was 953 KB stripped (222 KB compressed). The trampoline archive was 5.7 MB with 5250 members (128 KB compressed). A Consumer that used eight routines pulled in exactly eight members.

## Conclusion

- **Unprefixed BLASius names in global scope cause stub capture**: OpenBLAS bound 1205 of its own symbols to them, and a plain-named ILP64 provider returned wrong results. A library that exports only prefixed names, or hidden trampolines linked into the Consumer, leaves nothing to capture. The Python flow is free of stub capture with every library shape, because it loads `RTLD_LOCAL`.
- **Configuration cannot gate a preload for a Consumer that holds dynamic plain references**: the loader binds them in scope order before BLASius runs. Static trampolines remove the dynamic reference, so a stock-header object that can be relinked behaves like a prefixed one, and a preload reaches it only through the configured preload source.
- So the standard names belong outside `libblasius`: hidden weak trampolines as the default route for stock-header objects, and a shared weak forwarder library as an explicit opt-in for loader-level override, both built from the same tables. The plain products stay weak on ELF so that a provider's strong definitions win in a static link.
- **Every capability survives**: preload override through a preload source that reads only the named `LD_PRELOAD` objects, stock-header objects through either plain product, and zero-cost replacement by link order. The cost is about 0.3 ns per hop.
- **The width of a preload must come from configuration or a preset**, never from the names.
- **A preloaded plain-named provider captures other plain-named providers** loaded by path. A preload source therefore depends on targeted rebinding, or on refusing those combinations.
- Consumer-slot rewriting works but misses later-loaded Consumers and writes memory BLASius does not own; the read-only scan costs tens of microseconds and reports Bypasses safely.
- A stock-header shared object that links neither plain product still links with `-shared`; a check of its undefined symbols against the plain-name list catches it for every kind of Consumer, where `-z defs` cannot.

## Limits

- **The real `libblasius` was not used.** Every case ran against the stand-in described above. The call-overhead figures therefore leave out the thread-count check that the library's stubs make.
- **macOS was not run.** The Mach-O rows are compile-only. Mach-O symbol strength for the shared forwarders, and the claim that the preload source must use named images there, are inferred from the macOS dyld behaviour in [macOS dyld override mechanics](macos-dyld-override.md) and [macOS arm64 smoke test of provider assumptions](macos-arm64-smoke.md).
- **Inferred, not run:** that the renamed Shipped baseline is immune to capture by a preload (shown with scipy-openblas only); auditwheel and delocate handling of the two plain products; threadpoolctl's treatment of the forwarder library; plain Fortran names through trampolines.
- **Not run:** aarch64 (trampoline text exists, unassembled), musl, other glibc versions; a reference LAPACK 3.12 library with `_64` names (the system's 64-bit CBLAS and LAPACKE are OpenBLAS with plain names); AOCL or ArmPL as the preloaded or captured provider; TSan, jemalloc, mimalloc; thread control on a preloaded provider; a Swap to and from the preload source; rebinding for MKL captured by a preloaded ILP64 OpenBLAS; slot rewriting while other threads call through the slots; `/etc/ld.so.preload`, `ld.so --preload` and secure-execution mode.
- Unsuffixed-ILP64 objects (`-DMKL_ILP64`, OpenBLAS `INTERFACE64`), which reference plain names with 64-bit integers, were not measured.

## Used by

- [ADR 0002: prefixed exports, with standard names in separate compat libraries](../adr/0002-prefixed-exports-with-compat-libraries.md)
- [ADR 0003: link-time-bound providers register a symbol table](../adr/0003-link-time-providers-register-a-symbol-table.md)
- [ADR 0009: Swap is prepare-then-publish over retained immutable symbol tables](../adr/0009-swap-is-prepare-then-publish-over-immutable-symbol-tables.md), for the read-only scan and its cost
- [ADR 0010: v1 exports no Fortran-style names](../adr/0010-v1-exports-no-fortran-style-names.md)
