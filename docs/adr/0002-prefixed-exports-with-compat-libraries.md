---
status: accepted
---

# Prefixed exports, with standard names in separate compat libraries

`libblasius` exports only prefixed names: `blasius_cblas_dgemm` for LP64 and `blasius_cblas_dgemm_64` for ILP64. `blasius.h` maps source-level `cblas_dgemm` and `cblas_dgemm_64` onto them with asm labels. The standard unprefixed CBLAS/LAPACKE names ship in separate libraries that a Consumer opts into by linking them.

Both name paths have to stay possible, and so do `LD_PRELOAD` override, unchanged stock-header objects, and zero-cost replacement at link time. Two measured facts decide where the standard names can live:

1. When a Consumer's object holds dynamic references to unprefixed names, the loader binds them in scope order. So a preload, or any unprefixed provider already in global scope (MKL after its first call, a third party's MKL, an `RTLD_GLOBAL` OpenBLAS), takes those calls, and BLASius configuration can't stop it.
2. Unprefixed BLASius names in global scope capture providers. OpenBLAS bound 1205 of its own symbols to them, and an unprefixed ILP64 provider returned wrong results.

| Artifact | Contents | Role |
|---|---|---|
| `libblasius.so` (`BLASius::blasius`) | Prefixed names, strong | Every Consumer |
| `libblasius_compat.a` (`BLASius::compat`) | Hidden weak trampolines, standard name → prefixed stub, one member per routine | Default route for stock-header objects. The references are settled at static link time, so nothing can capture them |
| `libblasius_compat64.a` (`BLASius::compat64`) | The same, with unsuffixed names taking 64-bit integers (`-DMKL_ILP64` style) | Unsuffixed-ILP64 objects. It never shares a link with `compat` or `override`, and CMake rejects a target that links it with either |
| `libblasius_override.so` (`BLASius::override`) | Shared weak forwarders built `-fno-plt`, LP64 standard names plus `_64` | Opt-in: the loader may override these, so `LD_PRELOAD` or a provider earlier on the link line wins at zero cost |

The trampolines and forwarders are weak, so a provider's strong definitions win in a static link: that is the link-time Bypass.

## The `preload` provider source

Without the override library, `LD_PRELOAD` override is a configuration choice. The `preload` provider source takes the Active provider from preloaded objects, through dispatch:

- **Selecting it.** A Slot is served by the source only when its provider identity selects it: the provider word `preload`, or `binding=preload` in its Provider spec, from any configuration source. The process-wide `preload` field (`named`, `global`, `named,global` or `none`; `named` when unset) says only what "preload" means: `named` takes the objects in `LD_PRELOAD` (`DYLD_INSERT_LIBRARIES` on macOS) by handle, in order; `global` takes `dlsym(RTLD_DEFAULT)`, skipping BLASius's own objects. A list falls through once per width, when the Slot prepares, never per routine. A routine the chosen object lacks is a Gap.
- **Build.** CMake's `BLASIUS_PRELOAD_SOURCES` lists which sources are compiled in: `named;global` by default on Linux, `named` on Apple. `global` is refused at configure time on Apple, where Accelerate's legacy CBLAS is already in `RTLD_DEFAULT`.
- **Width and Symbol mangling** come from a preset matched on the defining object's file name or soname, or from configuration, never from probing: the names can't tell the width. An ILP64 OpenBLAS with plain names, taken as the LP64 source, returned wrong `LAPACKE_dgesv` and `LAPACKE_dgetrf`. An object no preset recognises is taken only at a width the configuration states.
- **Off.** When a preloaded object defines dense names and no Slot selects the source, BLASius logs one Warning. A read-only scan reports which Consumers are bound elsewhere.
- `RTLD_NEXT`, `/etc/ld.so.preload` and `ld.so --preload` are not supported. `RTLD_NEXT` searches after the calling object, and preloaded objects come before everything but the executable.

## Headers and tools

The header has two independent switches, defined before the include:

- **Names.** By default, source-level standard names reference the prefixed symbols through asm labels. `BLASIUS_PREFIXED` declares only the `blasius_*` spellings, so the header can share a translation unit with a stock `cblas.h`. `BLASIUS_COMPAT` references the unprefixed names, for a Consumer that links `compat`, `compat64` or `override`.
- **Width of unsuffixed names**: LP64 by default, or `BLASIUS_ILP64`. The `_64` spellings always take 64-bit integers.

ILP64 integers are spelled `int64_t`, and `#define BLASIUS_INT64 long long` before the include overrides that, because gcc rejects, in C, a caller that passes `int64_t*` where the header says `long long*`, although the ABI is identical. The C part of the header uses `typedef`, because C has no `using`. C++ uses `using`, and the C++20 wrapper adds overloads that accept either 64-bit pointer spelling.

The package also ships `blasius/redirect.h` (`#pragma redefine_extname`) and `blasius-redirect.syms` (an `objcopy --redefine-syms` map), which move unchanged source or compiled objects onto prefixed names. A CMake post-link check, `blasius_check_names(<target>)`, catches a shared object that references unprefixed names but linked none of `compat`, `compat64` and `override`. Such an object otherwise links silently with `-shared`, then fails to load, dies at its first call, or binds to whatever provider is in global scope. `-z defs` would also catch it, but it is only advised, because it rejects every CPython extension module.

## Considered options

- **Both name sets in `libblasius`.** Every executable that links it carries stub capture. A preload can never be turned off for stock-header Consumers. And `_64` keeps colliding with MKL's and LAPACK 3.12's exports.
- **Standard names behind a CMake build option.** A wheel holds one build, and two export sets would sit under one SONAME, which splits the ABI.
- **Only a shared forwarder library.** Every stock-header Consumer would stay capturable, because its references stay dynamic.
- **Strong trampolines.** With a static provider forced in whole, strong trampolines are rejected as multiple definitions; weak ones yield to the provider's strong definitions, which keeps the link-order Bypass.
- **Rewriting Consumers' relocation slots** so configuration could undo a preload. It works mechanically, but it misses any Consumer loaded after the pass (nothing short of `LD_AUDIT`, set before the process starts, reports a later `dlopen`), writes loader-owned memory in objects BLASius did not load, fails where RELRO is sealed, races with in-flight calls through the slot, and cannot repair pointers already copied out of a slot.
- **Symbol versions, protected visibility, `-z now`, `DT_NEEDED` order.** Measured; none of them prevents Consumer capture.
- **Object-like macros instead of asm labels.** They also produce prefixed references, but they rename a stock header's declarations in the same translation unit into conflicting ones.
- **`--defsym cblas_dgemm=blasius_cblas_dgemm`.** It can't alias onto a shared-library symbol with GNU ld or lld.

## Consequences

- A stock-header object needs `BLASius::compat`, `BLASius::compat64` or `BLASius::override` on its link line. `libblasius` alone does not satisfy it.
- `LD_PRELOAD=<provider> ./app` overrides an app that links only `libblasius` only when a Slot selects the `preload` source, and then the call goes through dispatch and costs what any dispatched call does ([Known limitations](../FAILURES.md#known-limitations) has the measured figure). Each compat or override hop costs about 0.2 to 0.3 ns over the prefixed stub (x86_64, OpenBLAS 0.3.34). The forwarder library is about 1 MB stripped, and the trampoline archive about 5.7 MB with 5250 members, of which a Consumer pulls only the routines it uses.
- Stub capture remains only in processes where `libblasius_override` is in global scope, or, for a provider whose names begin with `scipy_`, the drop-in libraries of [ADR 0017](0017-numpy-and-scipy-wheels-are-served-in-process.md), or, for plain names, those of [ADR 0018](0018-plain-name-drop-in-libraries-have-their-own-directory.md). The Python flow (`RTLD_LOCAL`) was measured free of it with every library shape. Isolation against it is ADR 0001.
- A preloaded unprefixed provider captures other unprefixed providers loaded by path. The `preload` source therefore depends on targeted rebinding, or on refusing that combination where rebinding is unavailable (ADR 0001).
- **On macOS,** the `named` source and the override library pass their tests on an Intel Mac (macOS 15.8.5) and on Apple Silicon (macOS 15). The override library keeps weak forwarders on Mach-O, and building with `BLASIUS_OVERRIDE_MACHO_STRONG` defined makes them strong, which is untested. Standalone probes on an Intel Mac (macOS 15) and on GitHub-hosted macOS 15 arm64 runners show the trade-off: weak forwarders bind through weak coalescing, so only a provider that itself sets `MH_WEAK_DEFINES` overrides them at load time, and any such image can take a Consumer that loads after it. Accelerate doesn't set that flag. Strong forwarders bind two-level, so only `__interpose` replaces them. Both keep the link-order Bypass.

Evidence: [Exported names: plain or prefixed](../findings/exported-names.md), [Consumer capture by a provider's global symbols (Linux)](../findings/consumer-capture.md), [Consumer capture on macOS](../findings/macos-consumer-capture.md), [macOS dyld override mechanics](../findings/macos-dyld-override.md).
