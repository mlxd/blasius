<!-- SPDX-License-Identifier: Apache-2.0 -->
# Targeted rebinding gates

## Question

Targeted rebinding ([Provider symbol isolation in one process](provider-isolation.md)) has to pass three gates before it can carry provider isolation:

1. Load cost under 50 ms per provider, MKL included.
2. Correct on aarch64.
3. Correct for [ArmPL](armpl-provider.md) and for AOCL ILP64.

Can it meet them? And along the way: which definitions should it rebind to, and should OpenMP runtimes be part of the rebinding set?

## System

- x86_64, AMD Zen 3, 8 physical cores. glibc 2.44, GCC 16.2.
- aarch64 emulated with `qemu-aarch64-static` 14.2.0, in an x86_64 container running a distribution's aarch64 glibc user space, cross-compiled with the distribution's `aarch64-linux-gnu` GCC. No aarch64 hardware.
- Providers on x86_64: system OpenBLAS 0.3.34 in both widths; the scipy-openblas32/64 copies bundled in the SciPy 1.18.0 and NumPy 2.5.1 wheels; MKL 2026.1.0 `libmkl_rt.so.3` (PyPI `mkl` wheel) on its INTEL, GNU and SEQUENTIAL layers; AOCL 5.3 LP64 from AMD's `aoclda` 5.3 wheel (bundles LLVM `libomp`); AOCL 5.3.2 ILP64 built from AMD's BSD-licensed `aocl-utils`, `blis` (with CBLAS, `-b 64 -i 64`, OpenMP, `amdzen`) and `libflame` (with LAPACKE, `ENABLE_ILP64`) sources with GCC, so it runs on `libgomp`.
- Providers on aarch64: ArmPL 26.07 from Arm's arm64 `.deb` (all four variants: `lp64`, `ilp64`, `lp64_mp`, `ilp64_mp`; a GCC build, so the `_mp` variants need `libgomp` in global scope first), the distribution's OpenBLAS, and the scipy-openblas32/64 manylinux aarch64 wheels.
- Allocators: glibc, tcmalloc, mimalloc; jemalloc on aarch64 only. ASan and TSan on x86_64.

## Method

The harness is the one described in [Provider symbol isolation in one process](provider-isolation.md), with one more mode, `fast`: the same rebinding decision rule, with a faster lookup.

- **Reference walker.** For each relocation, `dlsym` over the provider handle's scope and a `dladdr1` to decide whether the current target is "inside" the provider. `dladdr` scans an object's symbol table linearly.
- **Fast walker.** For each relocation and each object the provider owns, look the name up in that object's own `DT_GNU_HASH` (or `DT_HASH`) table, and decide "inside" with a binary search over the sorted load spans of the owned objects. No `dlsym` over the handle's scope and no `dladdr1` per relocation. IFUNC definitions still go through `dlsym`, so their resolver runs. Symbols with hidden (non-default) versions are skipped, as `dlsym` skips them.

After every fast row, the reference walker runs in dry-run mode and reports `remain`, the number of slots it would still change. `remain=0` means the fast walker changed everything the reference would.

Timing: the median of 15 fresh processes per row on x86_64. "Rebind" is the walk alone. "Prepare" is `dlopen`, prime, rebind and init, which is what one Swap's prepare step pays.

Further probes:

- **MKL layers after priming.** Open `libmkl_rt` `RTLD_LOCAL`, prime it with one `cblas_ddot`, rebind, then call `cblas_dgemm`, `LAPACKE_dgesv`, `dsyev`, `dgesdd`, a VML function, a DFTI transform, a sparse `mv`, `MKL_Set_Num_Threads_Local` and the first `_64` calls one at a time. After each, list the objects that loaded and count the slots still bound outside the provider.
- **Weak definitions.** Count rebinds whose owned definition is `STB_WEAK` or `STB_GNU_UNIQUE`, and rerun the failing and passing rows with those left to normal resolution (`RF_SKIP_WEAK=1`).
- **OpenMP ownership.** With `RF_OWN_OMP=1`, treat an OpenMP runtime as owned when the provider's own load brought it in, so its slots are rebound to it. Rows: MKL INTEL and GNU layers, GCC-built AOCL ILP64 (`libgomp`), AMD-binary AOCL LP64 (LLVM `libomp`), in both load orders, and with a runtime already in global scope.
- **aarch64**: every provider clean and with the stub names global, under each allocator; one width with the other width's library global; and rotation across providers.

## Results

### Load cost (gate 1): met

| Provider (x86_64) | Entries rebound | Reference walker | Fast rebind | Fast prepare (max) |
|---|---|---|---|---|
| OpenBLAS, nothing to rebind | 0 | — | 0.09 ms | 1.8 ms (2.2) |
| OpenBLAS, stub names global | 1205 | 87 ms | 0.20 ms | 2.1 ms (3.1) |
| scipy-openblas64, stub names global | 0 | 322 ms | 0.20 ms | 1.9 ms (2.0) |
| AOCL LP64 (AMD binary), stub names global | 1192 | 1.77 s | 0.74 ms | 3.4 ms (3.5) |
| AOCL ILP64 (from source), stub names global | 1192 | 3.56 s | 0.81 ms | 3.5 ms (4.8) |
| MKL LP64 or ILP64, primed, stub names global | 35620 + 52 data | 12.1 s | 3.8 ms | 7.7 ms (8.4) |
| MKL both widths, one load | same | — | 3.9 ms | 7.8 ms (8.1) |
| MKL LP64 with ILP64 OpenBLAS global | same | — | 3.8 ms | 7.6 ms (8.2) |

- The fast walker's rewrite set is identical to the reference's: the same counts and `remain=0` on every row.
- Most of MKL's 35620 entries are not capture fixes. They are unresolved lazy slots in the layers `libmkl_rt` opens itself with `RTLD_LAZY`, which rebinding resolves eagerly to their owned definitions.
- Under sanitizers, MKL's prepare takes 14.5 ms (ASan) and 50.8 ms (TSan). Rebinding passes under both; TSan exits 66 on warnings from the uninstrumented providers.

### aarch64 (gate 2): passes under emulation

- **ArmPL, all four variants:** captured under `RTLD_LOCAL` with the stub names global; the fast walker passes under every allocator with `remain=0`. It rebinds 1232 slots, or 1235 under tcmalloc and jemalloc, where three C++ weak names appear.
- ArmPL LP64 with ILP64 OpenBLAS global: `WRONG` under `RTLD_LOCAL`, passes with rebinding. scipy-openblas32 with scipy-openblas64 global: crashes (`rc=139`) under `RTLD_LOCAL`, passes with rebinding.
- Rotation of ArmPL ILP64 with ILP64 OpenBLAS, and of ArmPL LP64 `_mp` with OpenBLAS, passes with the stub names global.
- The rebind step takes 9.6 to 10.5 ms for ArmPL and about 6 ms for OpenBLAS under qemu. The whole prepare is about 128 ms for ArmPL, dominated by `dlopen` of a library with about 40,000 symbols under emulation. These are not gate numbers.
- The distribution's aarch64 OpenBLAS ships LAPACKE as a separate library, so only `cblas_dgemm` runs on it, and it has no internal LAPACKE call to capture.

### ArmPL and AOCL ILP64 (gate 3): met

- AOCL ILP64 with the stub names global is captured under `RTLD_LOCAL` (`INTRUDED LAPACKE_get_nancheck`). The fast walker passes under glibc, tcmalloc, mimalloc, ASan and TSan with `remain=0`, against OpenBLAS LP64 global, against MKL global, and in Swap-style rotation with ILP64 OpenBLAS.
- AMD's binary AOCL LP64 with ILP64 OpenBLAS global aborts (`rc=134`) under `RTLD_LOCAL` and passes with rebinding.
- ArmPL: as above.

### Other x86_64 rows

- Every plain-named provider is captured under `RTLD_LOCAL` when the stub names are global, and the fast walker fixes every one under every allocator. The prefixed scipy-openblas builds are never captured.
- **MKL LP64 by path with ILP64 OpenBLAS global** crashes under `RTLD_LOCAL` (a `malloc.c` assertion, `rc=139`). Unprimed rebinding also crashes. Primed rebinding passes.
- OpenBLAS LP64 with ILP64 OpenBLAS global crashes under `RTLD_LOCAL`, and scipy-openblas32 with scipy-openblas64 global gives `WRONG`. Rebinding fixes both.
- **MKL after priming.** One `cblas_ddot` brings in the core, threading, `intel_lp64`, `def` and `vml_def` layers. After rebinding, nothing new needs rebinding through any of the calls listed under Method, `_64` included; `_64` loads no separate ILP64 layer. The only later object is `libtbbmalloc.so.2` (INTEL layer, first `dgemm`), which has nothing to rebind. One prime per load covers both widths and every threading layer.

### Weak definitions

- The OpenBLAS and AOCL capture fixes rebind no weak definitions.
- MKL: 300 of its rebinds have weak owned definitions, 299 of them C++ vague-linkage names (`_Z…`), all functions.
- AOCL under a preloaded tcmalloc: 1 to 5 `std::string` members, because tcmalloc exports the same template instantiations.
- With weak and unique definitions left to normal resolution, every MKL threading layer and width, MKL LP64 with ILP64 OpenBLAS global, and AOCL under tcmalloc still pass. Rebinding weak *data* would split one-definition identity (typeinfo, guard variables, template statics).

### OpenMP in or out of the rebinding set

- **Treating the provider's OpenMP runtime as owned changed nothing in any row.** A provider opened `RTLD_LOCAL` already binds its OpenMP slots to the runtime its own load brought in. A runtime that was already loaded is shared, so it was not "brought in" under either rule.
- **The failures are runtime-family conflicts, which rebinding cannot fix.** AMD-binary AOCL (LLVM `libomp`) with MKL INTEL (`libiomp5`) aborts in both load orders with `OMP: Error #15: Initializing libomp.so, but found libiomp5.so already initialized.` (or the reverse). In `libblasius`, which rebinds no OpenMP symbols and checks each provider's serving runtime, only one order is a conflict: AOCL then MKL INTEL is refused before the second runtime starts, and MKL INTEL then AOCL is accepted, with AOCL served correctly by `libiomp5`. The intermittent `rc=139` in AMD-binary AOCL rows with short-lived caller threads is the LLVM `libomp` thread-exit use-after-free ([AOCL and the LLVM `libomp` thread-exit crash](aocl-libomp-crash.md)).
- A `libiomp5` in global scope captured GCC-built AOCL's `GOMP_*` calls, but only when that provider loaded after another `libgomp` user. Results stayed correct, because `libiomp5` implements the GOMP ABI. A global LLVM `libomp` or `libgomp` captured nothing.

### Same vendor, both widths

ArmPL ILP64 by path with ArmPL LP64 global, and the reverse: results are correct with rebinding, but the process aborts at exit with `free(): double free detected in tcache 2`, with or without weak definitions skipped. ArmPL's constructors ran inside `dlopen` against the other width's global copy, before rebinding could act, and ArmPL has no init hook.

## Conclusion

A hash-table walker meets the 50 ms gate with a wide margin: 3.8 ms to rebind primed MKL and under 8 ms for its whole prepare step on x86_64, with the same rewrite set as the reference walker. ArmPL (all four variants, aarch64 under emulation) and AOCL ILP64 pass. Two rule refinements come out of it:

- Rebind only to `STB_GLOBAL` owned definitions. Weak and unique definitions keep normal resolution, which avoids splitting C++ one-definition identity and changes no result.
- Keep OpenMP runtimes out of the rebinding set. Rebinding them changes nothing, and the real hazard is two runtime families in one process, which belongs with per-provider runtime facts and a Swap refusal or Warning.

A library whose two widths share names (ArmPL LP64 and ILP64) cannot be made safe by rebinding, because its constructors run before rebinding can act. That combination stays refused.

## Limits

- **aarch64 was emulated only.** No row ran on aarch64 hardware.
- **Symbol-version requirements on relocations are not checked.** The fast walker skips hidden versions as `dlsym` does; none of the measured providers version their API names.
- **Not tested:** jemalloc on x86_64; an in-tree strict test allocator; macOS, where two-level namespaces apply instead ([macOS arm64 smoke test of provider assumptions](macos-arm64-smoke.md)).
- The constructor window from [Provider symbol isolation in one process](provider-isolation.md) remains: a provider with no init hook whose constructor binds into another copy is not repaired.

## Used by

- [ADR 0001: targeted rebinding for provider isolation](../adr/0001-targeted-rebinding-for-provider-isolation.md)
- [Loading and isolating providers](../internals/loader.md), for `src/isolation/elf_rebind.cpp`, which is derived from the fast walker
