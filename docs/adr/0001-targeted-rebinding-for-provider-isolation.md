---
status: accepted
---

# Targeted rebinding for provider isolation on Linux

On glibc, a provider opened with `RTLD_LOCAL` still resolves its own by-name references against global scope first, so any same-named definition already in global scope wins. Two kinds of Capture follow:

- **Stub capture.** If BLASius's unprefixed CBLAS/LAPACKE names are in global scope, a plain-named provider's internal call (`LAPACKE_dgeqrf` calling `LAPACKE_dgeqrf_work`) re-enters BLASius: the wrong index width for an ILP64 provider, or the wrong provider mid-Swap. Since `libblasius` exports only prefixed names (ADR 0002), this happens only in a process where `libblasius_override` is in global scope: linked into an executable, opened `RTLD_GLOBAL`, or preloaded.
- **Cross-provider capture.** Another copy of a provider in global scope, for example one a Python wheel opened `RTLD_GLOBAL`, takes the internal names of a provider BLASius loads. Measured, that gave wrong results on x86_64 and crashes on aarch64.

BLASius opens providers with `RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE` and then **rebinds**: during Swap prepare, it rewrites each relocation in the provider's own objects that resolved outside them, whenever one of those objects defines the name itself. Everything else, `malloc`/`free` and OpenMP included, keeps resolving normally. Two optional hooks in a provider's preset cover what happens outside that step:

- **prime** runs one minimal call before rebinding, so a provider that loads its layers lazily (MKL) has them mapped. One prime per load covers both widths and every MKL threading layer.
- **init** calls the provider's own guarded initialiser after rebinding, repairing a constructor that a global copy hijacked during `dlopen` (OpenBLAS `gotoblas_init`).

The Linux prepare sequence is: refuse conflicts, preload the OpenMP runtime where needed, `open`, prime, rebind, init, then thread-control detection and the OpenMP runtime check.

## The owned set

Rebinding touches only the objects BLASius can prove are the provider's:

- the provider handle's `DT_NEEDED` closure, plus
- the layers it loads at prime. When the preset names its layer files (the `layers` field, for example MKL's core, threading, interface and CPU-dispatch layers), each loaded object of those names is a layer. Otherwise a layer is an object that appeared during the prepare and whose file is in the provider file's own directory.

A runtime load owns nothing that was mapped before it started, and a shared runtime stays out. A library that another thread loads or unloads during the prepare is left untouched. Every owned object is pinned while BLASius reads and writes it, by an `RTLD_NOLOAD | RTLD_NODELETE` handle, and the provider itself is opened `RTLD_NODELETE`. Rebinding writes references between owned objects that the loader does not track, so they stay mapped as long as the provider does.

Walks of the loaded objects read only what `dl_iterate_phdr` reports (load addresses, program headers, the mapped images) inside its callback, paths from the kernel (`/proc/self/maps`), and the `link_map`s of objects BLASius holds open. They never follow the loader's list or read its heap, not even `dlpi_name`, which a concurrent `dlclose` frees. That makes the walk safe against a concurrent `dlclose`, and clean under ThreadSanitizer without a suppression.

## The rewrite rule

- **Lookup.** For each `JUMP_SLOT`, `GLOB_DAT` and `ABS64` relocation, BLASius looks the name up in each owned object's own `DT_GNU_HASH` (or `DT_HASH`) table, and decides whether the current target is inside the provider with a binary search over the owned objects' sorted load spans. `dlsym` is used only to resolve IFUNC definitions, so their resolvers run.
- **Which definitions.** Any visible owned definition, global, weak or unique. Hidden and hidden-version definitions are skipped, as `dlsym` skips them. TLS references are never rebound.
- **Memory.** Slots outside writable memory are skipped. RELRO is lifted and restored over exactly the pages the loader protected. A failure is a Swap prepare failure, and the old provider stays Active.

## Binding modes

- **Runtime load**: the sequence above.
- **Dynamic link.** A provider the loader mapped before BLASius opened it (a Consumer's `DT_NEEDED`, or another component's `RTLD_GLOBAL` load) is adopted through `RTLD_NOLOAD` and goes through prime, rebind and init like a runtime load; its owned set is its `DT_NEEDED` closure. Its exports are also checked against the other loaded objects, because they may already sit in global scope beside another definition of the same names: a collision logs one Warning (Info when a Consumer depends on the provider), is reported through introspection, and makes Best-available search skip the candidate.
- **Static link** skips prime and rebind, because the static link already bound the provider's internals, and runs init (ADR 0003).
- **Preload.** While an unprefixed provider is preloaded, it is first in global scope, so a second unprefixed provider loaded by path must be rebound (primed first where its preset has a prime hook). Without that, measured results were wrong. Where rebinding is unavailable, that second provider is refused.

Rebinding is built for Linux on x86_64 and aarch64. On other ELF platforms nothing is rebound, and only the preload combination above is refused.

## What rebinding cannot fix

- **The same provider in both widths under the same names** (AOCL, plain-named OpenBLAS, ArmPL) is refused before anything is mapped, and the old provider stays Active. The second width's constructors run inside `dlopen` against the first width's copy, before rebinding can act: ArmPL then double-frees at exit even with rebinding, and AOCL's two widths cross-bind through one shared `libblis-mt.so.5` SONAME. One object that serves both widths under distinct names is allowed: MKL's `libmkl_rt` with `_64` names (oneMKL 2022.2.0 or later), or Accelerate's `$NEWLAPACK` and `$NEWLAPACK$ILP64`. That is one load with two symbol tables and no collision.
- **Two LLVM-family OpenMP runtimes.** OpenMP stays out of the rebinding set: counting a provider's own runtime as owned changed nothing in any measured case, because a provider opened `RTLD_LOCAL` already binds its OpenMP calls to the runtime its own load brought in. The real hazard is two runtime objects that both start: LLVM `libomp` with Intel `libiomp5` then aborts with `OMP: Error #15`. So Swap prepare measures the provider's serving runtime and refuses any second LLVM-family object (two `libomp` copies as well as `libomp` with `libiomp5`). `libgomp` beside one is not refused. See `GLOSSARY.md`, Serving runtime.

## Measured basis

Measured on x86_64 (AMD Zen 3, 8 physical cores, glibc 2.44) with system OpenBLAS 0.3.34 in both widths, the scipy-openblas32/64 copies, MKL 2026.1.0 on its INTEL, GNU and SEQUENTIAL layers, and AOCL 5.3 LP64 and 5.3.2 ILP64. aarch64 was emulated with `qemu-aarch64-static`, with ArmPL 26.07 (all four variants), the distribution's OpenBLAS and the scipy-openblas aarch64 wheels.

- **Capture without rebinding.** With BLASius's stub names in global scope, every plain-named provider was captured under `RTLD_LOCAL`; OpenBLAS bound 1205 of its own symbols to them. scipy-openblas32 with ILP64 OpenBLAS global gave wrong results on x86_64 and crashed on aarch64. A second OpenBLAS copy in global scope crashed the provider, and rebinding fixed that only together with the init hook. Unprimed, MKL stayed captured after rebinding.
- **With rebinding**, every row except the same-names-in-both-widths case above passed under glibc, tcmalloc and mimalloc (and jemalloc on aarch64), under ASan and TSan, and in Swap-style rotation across providers. TSan still reports warnings from inside the uninstrumented providers, with or without rebinding.
- **Load cost.** The hash lookup changes exactly the slots a per-relocation `dlsym`/`dladdr` walker changes, at a fraction of the cost. Primed MKL, with stub names global, rebinds 35,620 entries plus 52 data relocations: 12.1 s with the per-relocation walker, 3.8 ms with the hash lookup, and 7.7 ms (8.4 ms worst) for the whole prepare (`dlopen`, prime, rebind, init). OpenBLAS's prepare is about 2 ms and AOCL's about 3.5 ms. Under emulation ArmPL's rebind step takes about 10 ms. Most of MKL's entries are lazy slots in layers `libmkl_rt` opens itself, which rebinding resolves eagerly to their owned definitions.

## Considered options

- **`RTLD_DEEPBIND`** isolates against the hijacks, but it also redirects the provider's `malloc` and `free` to glibc's while libc's own internals (`strdup`, `getcwd(NULL, 0)`) keep using a preloaded allocator, so memory crosses allocators. Every OpenBLAS build aborted at exit under tcmalloc, jemalloc and mimalloc. ASan, TSan and MSan abort the process on a deep-bound `dlopen`. It also misses MKL, which opens its own layers without the flag. BLASius must work under alternative allocators and sanitizers.
- **`dlmopen` per provider** isolates fully, including two widths that share a SONAME, but each namespace costs its own libc, about 4.3 MB of resident memory and a thread pool. It stopped at 13 namespaces (`cannot allocate memory in static TLS block`), and a preloaded OpenMP runtime must be loaded into each one.
- **`RTLD_LOCAL` plus a collision scan that warns, and refusing plain-named ILP64 providers where BLASius's plain names are global.** It leaves the measured wrong results and crashes of cross-provider capture in place.
- **A per-relocation `dlsym`/`dladdr` walker.** It decides the same rewrites, but `dladdr` scans a symbol table linearly: 0.2 to 1.9 s per provider and about 12 s for MKL, far past a 50 ms budget for one Swap prepare.
- **Rebinding only `STB_GLOBAL` definitions.** It passed the same measured rows. But a provider whose own API names are weak definitions would stay capturable, so the rule stays "any visible owned definition".
- **Owning objects by snapshot difference** (everything mapped between a snapshot and the end of prime). It cannot tell who loaded an object, so a Consumer library that another thread loads in that window is rebound to the provider, and can be unloaded while rebinding writes to it.
- **Failing the prepare when a concurrent load is detected.** A Swap would then fail whenever another thread loads a library.

## Consequences

- BLASius carries ELF relocation-walking code for x86_64 and aarch64 that writes loader-owned memory, temporarily lifting RELRO protection.
- A provider loaded by path with no preset has no hooks, so a constructor hijacked during `dlopen` still crashes it. If it loads extra layers at run time from outside its own directory, those layers are not rebound. The remedy in both cases is a preset that names its hooks and layers. The user-facing rules are in [Providers](../PROVIDERS.md), "What BLASius rebinds for a provider (Linux)".
- The aarch64 results above come from emulation. The rebinding tests have since passed on aarch64 hardware with stand-in providers; the ones that need oneMKL do not apply there.
- macOS relies on two-level namespaces instead. BLASius always passes `RTLD_LOCAL` explicitly there, warns about a provider built flat, and rebinds nothing. Standalone probes on GitHub-hosted macOS 15 and 26 arm64 runners (virtual machines with SIP disabled) found that two-level namespaces isolate real providers, and that providers built flat or that weakly define CBLAS/LAPACKE names stay capturable. BLASius's own provider tests pass on an Intel Mac (macOS 15.8.5) and on Apple Silicon (macOS 15).

Evidence: [Provider symbol isolation in one process](../findings/provider-isolation.md), [Targeted rebinding gates](../findings/rebinding-gates.md), [macOS arm64 smoke test](../findings/macos-arm64-smoke.md).
