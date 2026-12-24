<!-- SPDX-License-Identifier: Apache-2.0 -->
# Consumer capture by a provider's global symbols (Linux)

## Question

A Consumer that calls standard names (`cblas_dgemm`) and has libblasius as a `DT_NEEDED` dependency expects its calls to go through BLASius. On glibc, a shared object's references are resolved against global scope before its own dependencies. So when a provider that exports the same plain names reaches global scope first, the Consumer's calls can bind to the provider and never reach BLASius: Consumer capture.

Does this happen in practice? Through which routes does a plain-named provider reach global scope, does load order or lazy binding decide which Consumers are captured, does targeted rebinding of the provider change anything, and which mitigations prevent it?

## System

- x86_64, AMD Zen 3, 8 physical cores. glibc 2.44, GCC 16.2, Clang 23.1, CPython 3.14.7.
- Providers: MKL `libmkl_rt.so.3` from the PyPI `mkl` wheel; system OpenBLAS 0.3.34 in both widths, LP64 `libopenblas.so.0` and ILP64 `libopenblas_64.so.0`, both under plain names.
- Allocator and sanitizer: gperftools `tcmalloc_minimal` by `LD_PRELOAD`; a GCC AddressSanitizer host.
- macOS was not run; see [Consumer capture on macOS](macos-consumer-capture.md).

## Method

- **A stand-in libblasius.** A shared library exporting eight names, `cblas_dgemm`, `cblas_ddot`, `LAPACKE_dgesv`, `LAPACKE_dgetrf` and their `_64` forms. Each stub counts its hits and forwards to a provider the stand-in opened the way BLASius opens providers: `dlopen(RTLD_NOW | RTLD_LOCAL)`, then a priming call for MKL, then optionally targeted rebinding. Variants: weak plain stubs; protected visibility; a symbol version node `BLASIUS_0` from a version script; and prefixed names (`blasius_cblas_dgemm`, …).
- **A Consumer.** A shared object with `DT_NEEDED` on the stand-in that calls the eight names and checks each result: a 2×2 `dgemm`, a length-3 `ddot`, and 2×2 `dgesv` and `dgetrf` whose `int` pivot array is oversized and checked past its end, so an ILP64 routine writing 8-byte pivots prints `WRONG`. It was built with plain references and with asm-label declarations (`void cblas_dgemm(...) __asm__("blasius_cblas_dgemm")`) for the prefixed variant, and also wrapped as CPython extension modules.
- **A build of BLASius's own library** from that time, which still exported plain names, stood in for the stand-in in two cases (LP64 calls only).
- **A step-driven host** reproduces the Python flow: it opens the stand-in `RTLD_NOW | RTLD_LOCAL` by absolute path, as a `ctypes` preload does, then opens Consumers `RTLD_NOW` (CPython's default `sys.getdlopenflags()`, `0x2`) before or after the provider's first call, and at chosen points opens other libraries `RTLD_GLOBAL`. The real CPython flow used a `ctypes` preload and two extension modules imported before and after the first BLAS call.
- **Each binding was recorded three ways**, and all three agreed in all 59 cases: the object the Consumer's relocation slot for each name points into; whether the stand-in's hit counter moved; and glibc's own record from a second run under `LD_DEBUG=bindings`. `LD_DEBUG=scopes` showed what each step added to global scope.
- **Cases.** The Python flow with each provider, eager and lazy provider load, the real library and real CPython; an executable that links libblasius; other routes to global scope (another package's `RTLD_GLOBAL` open, `LD_PRELOAD`, a third party using MKL, link-line order); lazy against eager binding; targeted rebinding; nine mitigations; and the capturing and prefixed cases again under tcmalloc and ASan.

## Results

### The Python flow

libblasius preloaded `RTLD_LOCAL`; Consumer A loaded before the provider's first call, Consumer B after.

| Provider | Consumer A | Consumer B |
|---|---|---|
| MKL | libblasius | **captured**: all 8 names bind to `libmkl_intel_lp64.so.3` |
| MKL, `MKL_INTERFACE_LAYER=GNU,LP64` | libblasius | plain names **captured** by `libmkl_gf_lp64.so.3`; `_64` names stay on libblasius |
| MKL, provider loaded eagerly at `import` | **captured** | **captured** |
| OpenBLAS, both widths | libblasius | libblasius |
| MKL, BLASius's own library | libblasius | **captured** (slot and `ld.so` record) |
| MKL, real CPython, two extension modules | libblasius | **captured** |
| OpenBLAS, real CPython | libblasius | libblasius |

- **Why MKL and not OpenBLAS.** `libmkl_rt` itself stays local, but its first BLAS/LAPACK call opens its layers `RTLD_GLOBAL`: glibc's scope record shows `libmkl_core.so.3`, then `libgomp.so.1`, `libmkl_gnu_thread.so.3` and `libmkl_intel_lp64.so.3` added to global scope. The interface layer exports the plain CBLAS/LAPACKE names, and the Intel interface layer exports the `_64` names too. An OpenBLAS opened `RTLD_LOCAL` adds nothing to global scope.
- A captured Consumer binds to MKL's interface layer, so it bypasses `libmkl_rt`'s own layer selection as well as BLASius.
- **Eager load makes it worse**: with the provider primed at import, every Consumer is captured, the first included.
- A program that is linked and loaded with `ctypes.CDLL` after BLAS was first used, as a JIT-compiled program is, is a Consumer B every time.

### libblasius in global scope

An executable that links libblasius, linked `-z lazy` or `-z now`, with MKL or OpenBLAS: the executable and a later `dlopen`ed Consumer both bind to libblasius. libblasius is in global scope from startup, ahead of anything MKL adds later, and glibc takes the first definition in scope order. This is the configuration that has stub capture instead (the provider's own calls re-entering BLASius), so with plain names a process gets one capture or the other.

### Other routes to global scope

| Route | BLASius's provider | Result |
|---|---|---|
| Another package opens OpenBLAS `RTLD_GLOBAL` before `import blasius` | MKL | plain names → **OpenBLAS**; `_64` names stay (OpenBLAS has none) |
| The same open, between Consumers A and B, of the OpenBLAS BLASius already holds `RTLD_LOCAL` | OpenBLAS | A stays; B's plain names → **OpenBLAS**. The second open promotes the loaded library to global |
| `RTLD_GLOBAL` open of the **ILP64** OpenBLAS (plain names, 64-bit integers) | MKL | LP64 plain names → `libopenblas_64.so.0`; `LAPACKE_dgesv` returns **`WRONG`** |
| `LD_PRELOAD=libopenblas.so.0`, Python flow or an executable linking libblasius | MKL | plain names → **OpenBLAS** |
| `LD_PRELOAD=libmkl_rt.so.3`, executable linking libblasius | OpenBLAS | all 8 names → **`libmkl_rt.so.3`** (it exports `_64` names too) |
| Executable linking libblasius, then an `RTLD_GLOBAL` OpenBLAS open | MKL | **not captured**: libblasius is earlier in global scope |
| A third party opens MKL `RTLD_LOCAL` and calls it once; BLASius never loads MKL | OpenBLAS | all 8 names → **`libmkl_intel_lp64.so.3`**; BLASius reports OpenBLAS active while the Consumer runs MKL |
| The same with `MKL_INTERFACE_LAYER=ILP64` | OpenBLAS | all 8 → `libmkl_intel_ilp64.so.3`; LP64 `LAPACKE_dgesv` **`WRONG`** |
| Executable link line: libblasius, then OpenBLAS | MKL | libblasius |
| Executable link line: OpenBLAS, then libblasius | MKL | plain names → **OpenBLAS** |

- **Wrong results.** `cblas_dgemm` still returned the right answer against the ILP64 libraries, because its integer arguments travel in zero-extended registers. `LAPACKE_dgesv` wrote 8-byte pivots into the Consumer's `int` array. `dgemm` passing is an accident of the calling convention.
- **The `LD_PRELOAD` override is the same mechanism.** A preloaded plain-named provider taking the calls of an executable that links libblasius is the intended override and every unwanted row above at once. Weak stubs play no part: glibc takes the first definition in scope order, weak or strong (`ld.so(8)`, `LD_DYNAMIC_WEAK`).
- Any component that uses `libmkl_rt` (a conda NumPy, a user's own extension) makes MKL's names global. BLASius can detect that but cannot prevent it.

### Lazy against eager binding

| Consumer | Result |
|---|---|
| Linked `-z lazy`, opened `RTLD_LAZY` before MKL's first call | **split**: `cblas_dgemm`, called first, binds to libblasius; the three names first called after MKL was primed bind to **MKL** |
| Linked `-z now`, or opened `RTLD_NOW` | all 8 names bind at load, all to libblasius |
| Lazy, and also takes `cblas_ddot`'s address | **one routine, two bindings**: the direct call goes to MKL, the call through the function pointer to libblasius (data relocations bind at load) |
| Real CPython with `sys.setdlopenflags(RTLD_LAZY)` | the first module is split as above; the second is fully captured |
| `ctypes.CDLL(path, mode=RTLD_LAZY)` | all slots stay unresolved: lazy |

- With lazy binding, the first call of each routine decides its binding for the life of the process. `-z now` or `RTLD_NOW` makes a Consumer all-or-nothing, but does not decide which.
- CPython's import (`RTLD_NOW`) and `ctypes.CDLL` with its default mode bind eagerly. `_ctypes` ORs `RTLD_NOW` into the mode, yet with the `RTLD_LAZY` bit also set binding stayed lazy on glibc. C and C++ hosts that open plugins `RTLD_LAZY` are the lazy case.

### Targeted rebinding

| Base case | Rebinding did | Consumer result |
|---|---|---|
| MKL, Consumer B | 35620 function and 52 data slots rebound in 6 MKL objects | B still **captured** |
| Lazy split | the same | still **split** |
| Executable linking libblasius | the same | still libblasius |
| `RTLD_GLOBAL` OpenBLAS between A and B | 0 slots (OpenBLAS was clean) | B's plain names still → **OpenBLAS** |
| MKL, Consumer B, then the Consumer's own 8 slots repointed at libblasius | — | all through BLASius |

Targeted rebinding makes the provider's references point back into the provider; the slots that matter here are the Consumer's. Rewriting the Consumer's slots works mechanically, but has no trigger: a captured Consumer never calls BLASius again, and glibc gives no notice when one is loaded, short of `LD_AUDIT`. Rebinding MKL took about 12.1 s per load in each of the four runs.

### Mitigations

Python flow, MKL primed before the Consumer loads, unless noted.

| Mitigation | Prevents capture? |
|---|---|
| Consumer linked `-z now` | **No.** Only removes the split |
| Symbol version node (`cblas_dgemm@BLASIUS_0`) | **No**: `libconsumerB_ver.so -> libmkl_intel_lp64.so.3 [BLASIUS_0]`. Also no against a global OpenBLAS, or `LD_PRELOAD` of one with an executable linking libblasius |
| Protected visibility on the stubs | **No.** It governs references from inside libblasius, not the Consumer's |
| `DT_NEEDED` order inside the Consumer | Only decides between the Consumer's own dependencies (libblasius first is fine, OpenBLAS first captures); **no** once MKL is global, because global scope is searched first |
| `DT_NEEDED` order of an executable | Yes for that executable, since its dependencies *are* global scope |
| `RTLD_DEEPBIND` on the Consumer's `dlopen` | Yes, but BLASius doesn't open Consumers, and deep binding breaks preloaded allocators and sanitizers ([Provider symbol isolation](provider-isolation.md)) |
| Preload libblasius `RTLD_GLOBAL` | Yes, when nothing plain-named was global earlier; brings back stub capture. **No** after an earlier `RTLD_GLOBAL` OpenBLAS |
| Detection scan (`dlsym(RTLD_DEFAULT, name)` is not the own stub) | Detects MKL after priming, silent for OpenBLAS. Doesn't prevent |
| **Prefixed exports** (`blasius_cblas_dgemm`) through an asm-label header | **Yes**: all 8 bind to libblasius while global scope holds all 8 plain names in MKL. Also yes for an executable under `LD_PRELOAD=libopenblas.so.0`, and, with targeted rebinding, with an ILP64 OpenBLAS global (results correct) |

- **Why versioning fails.** glibc accepts an unversioned definition for a versioned reference, so that interposition keeps working (Drepper, *ELF Symbol Versioning*). MKL and OpenBLAS define no versions for these names.
- **Why scope order decides the rest.** `dlopen(3)` resolves a shared object's references in the main program and its dependencies, then objects opened `RTLD_GLOBAL`, then the object itself and its own dependencies. A Consumer's `DT_NEEDED` on libblasius is in the last group.
- **What prefixed names don't fix.** With an ILP64 OpenBLAS global and no rebinding, the prefixed Consumer reached libblasius, libblasius called MKL, and MKL's own by-name calls landed on the global OpenBLAS: `WRONG`, through BLASius. Targeted rebinding of the provider fixes that.
- **A stock-header object still links.** `-shared` allows undefined symbols, so an object with plain references links against the prefixed library without error. At run time it binds to MKL silently if MKL is global, and otherwise fails to load (`undefined symbol: LAPACKE_dgetrf_64`). Linking with `-Wl,-z,defs` rejects it (8 undefined references).
- The asm-label header compiled with GCC 16.2 and Clang 23.1 gives 8 prefixed and 0 plain undefined references.

### Allocators and sanitizers

The capturing case and the prefixed fix were repeated under `LD_PRELOAD=libtcmalloc_minimal.so.4` and with an ASan host. No binding changed.

## Conclusion

On glibc, a Consumer's calls bypass BLASius whenever a plain-named provider is in global scope before the Consumer binds and libblasius is not ahead of it. Which Consumers are captured depends on load order and on what other components in the process do, not on BLASius: MKL makes its layers global on first use, another package can open a provider `RTLD_GLOBAL`, and `LD_PRELOAD` puts one first. An ILP64 library under plain names returns wrong results to an LP64 Consumer, lazy binding can split one Consumer across two providers, and targeted rebinding of the provider changes none of it. Of the nine mitigations measured, only prefixed exported names prevent Consumer capture; symbol versions, protected visibility, `-z now` and `DT_NEEDED` order do not. Plain names therefore belong in a separate opt-in library, where a plain-named provider in global scope taking the calls is the accepted override. Prefixed names leave cross-provider capture in place, so provider isolation is still needed, and a stock-header object links silently against the prefixed library unless `-z defs` or a link-time check catches it.

## Limits

- **macOS was not run.** The Mach-O analysis is a separate finding: [Consumer capture on macOS](macos-consumer-capture.md).
- **Not run:** aarch64, musl, and glibc versions other than 2.44; reference LAPACK 3.12 `_64` libraries (the system's `libcblas64.so.3` and `liblapacke64.so.3` were OpenBLAS, which has no `_64` names); AOCL, ArmPL and scipy-openblas as the capturing library (scipy-openblas prefixes its names with `scipy_`, so it should not capture plain names, by reasoning); real Consumer packages; TSan, jemalloc and mimalloc.
- **Stub capture against a prefixed library** is expected to be gone, since it needs plain stubs in global scope, but a four-routine stand-in cannot show it.
- The MKL wheel's version was not recorded beyond its SONAME, `libmkl_rt.so.3`.

## Used by

- [ADR 0002: prefixed exports, with standard names in separate compat libraries](../adr/0002-prefixed-exports-with-compat-libraries.md)
- [ADR 0009: Swap is prepare-then-publish over retained immutable symbol tables](../adr/0009-swap-is-prepare-then-publish-over-immutable-symbol-tables.md), for detecting a dynamic Bypass at Swap
- [Adopting BLASius in a Consumer](../ADOPTING.md), on linking libblasius, moving to the exported names, and binding modes
- [Exported names: plain or prefixed](exported-names.md)
