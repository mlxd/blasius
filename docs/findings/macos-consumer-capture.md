<!-- SPDX-License-Identifier: Apache-2.0 -->
# Consumer capture on macOS

## Question

On Linux a Consumer's calls are captured when a plain-named provider reaches global scope first ([Consumer capture by a provider's global symbols](consumer-capture.md)). Mach-O images bind two-level by default: each undefined symbol records the library it comes from. On macOS 15 arm64, does a Consumer that links libblasius keep `cblas_dgemm` on libblasius when:

1. Accelerate's legacy BLAS is already in the process;
2. a provider with `MH_WEAK_DEFINES` is `dlopen`ed after the Consumer has bound;
3. the Consumer was built with `-undefined dynamic_lookup` (or `-flat_namespace`) and without libblasius on its link line;
4. a provider uses `__interpose`?

Each case applies to weak plain stubs, strong plain stubs and prefixed exported names, and to the `libblasius_override` library built with weak or with strong forwarders. Two Mach-O link questions ride along: how `#pragma redefine_extname` spells the new name, and what static registration with `weak_import` references and `-force_load` produces.

## System

- **Static half:** images cross-built on Linux and read back without running them.
- **dyld half:** the same probes, built and run on one Intel Mac: Core i5-8259U, macOS 15.8.5 x86_64, Command Line Tools only (Apple clang 17.0.0, ld-1167.5), SIP on. **arm64 has not been run.** Rows marked *Intel Mac* come from this run.
- Static half: x86_64 Linux, AMD Zen 3, 8 physical cores. Clang 23.1.1 and LLD 23.1.1 (`ld64.lld`), targeting `arm64-apple-macos15` and `x86_64-apple-macos15`, against hand-written text-based stubs (`.tbd`) for `libSystem` and the Accelerate framework.
- Read back with LLVM's Mach-O tools: `llvm-otool -hv`, `llvm-nm -m`, `llvm-objdump --macho --dyld-info` and `--exports-trie`.
- `ld64.lld` stands in for Apple's linker in the static half. On the Intel Mac, Apple's linker agreed with it on every link-time fact checked.
- Rows marked *measured* come from the standalone probes in [macOS arm64 smoke test of provider assumptions](macos-arm64-smoke.md), run with Apple's linker on a GitHub-hosted `macos-15` arm64 runner (a virtual machine with SIP disabled), not with BLASius.

## Method

Standalone images, plus BLASius's own sources where noted:

- **libblasius stand-ins** exporting `cblas_dgemm` as a weak plain stub, a strong plain stub, or a prefixed `blasius_cblas_dgemm`.
- **`libblasius_override` stand-ins** with forwarders built weak or strong, using the same one-macro switch as BLASius's override source.
- **Plain-named providers**: strong only; strong plus one dummy weak definition (which sets `MH_WEAK_DEFINES`); and an `__interpose` shim, one per target library.
- **Consumers** that link each stand-in; one with `-undefined dynamic_lookup` and nothing on its link line; one with `-flat_namespace`; one that links the `compat` archive.
- **BLASius sources compiled for Mach-O**: a call through `blasius/redirect.h` and through the `blasius.h` asm labels, in both widths; `src/compat/override.c` in both strengths; one `compat` archive member linked into a shared Consumer.
- **Static registration**: a registration object holding `weak_import` references, linked against a two-member provider archive that lacks one routine, with and without `-force_load`, with `-U _<name>`, with `-load_hidden`, `-all_load -hidden-l<name>` and both orders of `-force_load` and `-load_hidden`; and a sentinel variant that gives each entry a weak hidden default in its own section.

For each image: the header flags `MH_WEAK_DEFINES`, `MH_TWOLEVEL` and `MH_BINDS_TO_WEAK`; `N_WEAK_DEF` on each symbol; the bind recorded for `cblas_dgemm` (library ordinal, weak-coalesce lookup or flat lookup); the export trie; and whether the link succeeded. The x86_64 images were compared with the arm64 ones.

On the Intel Mac, each Consumer calls `cblas_dgemm` in a small host process and reports which image answered. The order of events is varied: Accelerate linked by the host, or `dlopen`ed before or after the Consumer binds; a provider inserted, or `dlopen`ed global or local, before or after the Consumer. Each row was compared with a prediction written down from the static half. 127 of 128 rows matched.

## Results

### How each Consumer kind binds `cblas_dgemm`

| Consumer links | Bind recorded | Reachable by |
|---|---|---|
| A weak plain stub | **weak-coalesce lookup** (the weak ordinal), no library named | Any image with `MH_WEAK_DEFINES` that exports the name: cases 2 and 4. Not case 1: Accelerate's `libBLAS` doesn't set the flag |
| `libblasius_override`, weak forwarders | **weak-coalesce lookup**, as above | As above |
| A strong plain stub | two-level, ordinal names libblasius | Case 4 only |
| `libblasius_override`, strong forwarders | two-level, ordinal names `libblasius_override` | Case 4 only |
| Prefixed libblasius | two-level to libblasius, as `_blasius_cblas_dgemm` | Only an `__interpose` shim aimed at `blasius_cblas_dgemm` on purpose; no provider exports the name |
| The `compat` archive | the trampoline is local to the Consumer; its own reference is two-level to libblasius `_blasius_cblas_dgemm` | As prefixed |
| Nothing (`-undefined dynamic_lookup`) | **flat lookup**; the header keeps `MH_TWOLEVEL` | Case 3: whatever exports the name first in load order |
| libblasius, with `-flat_namespace` | flat lookup, no `MH_TWOLEVEL`; **a weak stub's name stays a weak-coalesce bind** | Case 3, or the weak-coalesce rules for a weak stub |

The weak-stub row matches the `<weak-def-coalesce>` bind that Apple's linker recorded on macOS 15 (*measured*). x86_64 macOS gave identical header flags, bind kinds and export tries for every image.

### Static facts

| Check | Result |
|---|---|
| `#pragma redefine_extname cblas_ddot blasius_cblas_ddot` | The undefined symbol is `blasius_cblas_ddot`, **without** the Mach-O leading underscore: the new name is used as the assembler name |
| `blasius/redirect.h` | Spells it correctly: `_blasius_cblas_ddot`, `_blasius_cblas_ddot_64` and `_blasius_LAPACKE_dgesv` on arm64 and x86_64 macOS, the `_64` targets under `BLASIUS_ILP64`, and no underscore on ELF. Clang expands the macro inside the pragma |
| `blasius.h` asm labels | `__USER_LABEL_PREFIX__` gives `_blasius_cblas_ddot` and `_blasius_cblas_ddot_64` |
| `MH_WEAK_DEFINES` | Set by the weak plain stub, the weak override and a provider with one weak definition. Not set by the strong stub, prefixed libblasius, the strong override, a strong-only provider, or a Consumer linking `compat` |
| `MH_BINDS_TO_WEAK` | Set on Consumers of a weak stub or weak override, and on any image with weak definitions. Not set on strong, prefixed or `compat` Consumers |
| `__interpose` layout | One 16-byte `__DATA,__interpose` entry per pair: the replacement is a rebase and the replacee a bind. That bind is a weak-coalesce lookup when the target is weak, and two-level to the named library otherwise |
| BLASius's override source | Weak build: 5250 forwarders, all `weak external`; the dylib has `MH_WEAK_DEFINES` and 5250 of 5250 exports marked `weak_def`. Strong build (`-DBLASIUS_OVERRIDE_MACHO_STRONG`): 5250 `external`, no flag, no `weak_def` |
| BLASius's `compat` member | `weak private external _cblas_dgemm`. Linked into a shared Consumer it becomes local, is not exported, sets no `MH_WEAK_DEFINES`, and leaves one two-level bind to libblasius `_blasius_cblas_dgemm` |

### Static registration on Mach-O

| Check | Result |
|---|---|
| `weak_import` in the registration object | an undefined weak reference (`N_WEAK_REF`) |
| An unresolved `weak_import` at static link | **link error** (`undefined symbol`). A routine the provider lacks is not null by default, unlike an ELF weak undefined reference |
| `-U _<name>` | The link succeeds, but the entry becomes a **flat-namespace weak-import bind**: at run time it binds to any image in flat scope that exports the name, and is null only when none does |
| A weak reference against an archive member | **lld pulls the member** without `-force_load`, the opposite of GNU ld and lld on ELF |
| An executable carrying the registration object | exports the provider's `_cblas_dgemm` and internals, because Mach-O executables export their globals by default. A statically linked provider is then in flat scope unless loaded hidden |
| `-load_hidden <archive>`, `-all_load -hidden-l<name>` | provider routines and internals become non-external; the exports keep only the Consumer's own API |
| `-force_load X -load_hidden X` | **not hidden**: lld honours the first mention. `-load_hidden X -force_load X` is hidden. `-force_load` has no hidden form; `-all_load -hidden-l` forces and hides |
| Sentinel entries | With `-force_load` or `-all_load -hidden-l`, present routines resolve to the archive and the missing one stays on its sentinel, readable as a Gap: no `-U`, no flat bind, no `MH_WEAK_DEFINES`, nothing exported. Without forcing, every entry stays a sentinel |

### What dyld does in each case (Intel Mac)

"Weak" below means a weak plain stub or the override library with weak forwarders. "Strong" means a strong plain stub or the override library with strong forwarders.

| Case | Weak | Strong | Prefixed |
|---|---|---|---|
| 1. Accelerate linked by the host, or `dlopen`ed before or after the Consumer binds | libblasius | libblasius | libblasius |
| 2. `MH_WEAK_DEFINES` provider `dlopen`ed global, Consumer already bound | libblasius | libblasius | libblasius |
| 2. The same, Consumer loaded afterwards | **provider** | libblasius | libblasius |
| 2. `MH_WEAK_DEFINES` provider `dlopen`ed `RTLD_LOCAL`, Consumer loaded afterwards | libblasius | libblasius | libblasius |
| 2. Strong-only provider `dlopen`ed global, Consumer loaded afterwards | libblasius | libblasius | libblasius |
| Strong-only provider in `DYLD_INSERT_LIBRARIES` | libblasius | libblasius | libblasius |
| `MH_WEAK_DEFINES` provider in `DYLD_INSERT_LIBRARIES` | **provider** | libblasius | libblasius |
| 4. Inserted `__interpose` shim aimed at the Consumer's own target | **shim** | **shim** | **shim**, only when it names `blasius_cblas_dgemm` |
| 4. Inserted `__interpose` shim aimed at Accelerate's `cblas_dgemm` | libblasius | libblasius | libblasius |

An `__interpose` shim that is `dlopen`ed instead of inserted has no effect (run with the weak stub).

**Case 1 follows from one flag.** Accelerate's `libBLAS` and `libLAPACK` don't set `MH_WEAK_DEFINES`, so weak coalescing never considers them.

**Case 3, a Consumer without libblasius on its link line:**

| Consumer | Process | Served by |
|---|---|---|
| Plain name, `dynamic_lookup` | libblasius global, strong provider inserted | the provider |
| | libblasius global, then a strong provider | libblasius |
| | strong provider global, then libblasius | the provider |
| | Python flow: libblasius `RTLD_LOCAL`, Accelerate linked by the host | Accelerate |
| | libblasius `RTLD_LOCAL`, nothing links Accelerate | **Accelerate**; a load failure was predicted |
| Prefixed name, `dynamic_lookup` | libblasius global, with a provider inserted or Accelerate present | libblasius |
| | Python flow: libblasius `RTLD_LOCAL`, Accelerate linked by the host | nobody: it fails to load |
| `-flat_namespace`, weak stub | strong-only provider inserted | libblasius |
| | `MH_WEAK_DEFINES` provider inserted | the provider |
| `-flat_namespace`, strong stub | strong-only provider inserted | the provider |
| `-flat_namespace`, prefixed | strong-only provider inserted | libblasius |

The row that missed its prediction shows that Accelerate is always within reach of a flat lookup. dyld loads `libBLAS` into the process and marks it "delayed", even when only `libSystem` is linked. Before the Consumer loads, `dlsym(RTLD_DEFAULT, "cblas_dgemm")` finds nothing. The Consumer's flat lookup then activates `libBLAS`, and the call succeeds silently.

## Conclusion

- **Prefixed and `compat` Consumers are not captured.** They bind two-level to libblasius under names no provider exports, so only an `__interpose` shim that names a `blasius_` symbol on purpose reaches them.
- **Plain names plus `-undefined dynamic_lookup` are unsafe.** The Consumer binds to the first image in load order that exports the name. When libblasius is `RTLD_LOCAL`, Accelerate answers, even in a process that never asked for it. With prefixed names the same mistake is a load error.
- **For the override library, weak and strong differ in one way.** Weak forwarders make every Consumer of the override bind through weak coalescing and mark all 5250 exports `weak_def`. That allows a load-time override, but only by a provider that sets `MH_WEAK_DEFINES`. It also lets any global image with that flag and those names take a Consumer that loads after it, by load order rather than by choice. Accelerate is not such an image. Strong forwarders bind two-level, so only `__interpose` replaces them. Both keep the link-order Bypass, because the static linker settles that.

On Mach-O, static registration with `weak_import` differs from ELF in three ways: an unresolved `weak_import` fails the link, `-U` turns it into a capturable flat lookup, and a weak reference can pull archive members without `-force_load`. Apple's linker behaves the same way as `ld64.lld` in all three. The sentinel spelling avoids the first two but needs `-force_load` or `-all_load`, and forcing plus hiding needs `-all_load -hidden-l<name>` (or `-load_hidden` listed first). On the Intel Mac, a sentinel entry whose routine is missing stayed a readable Gap, even with a global definition of that name in the process. An executable that links a provider statically puts its plain names in flat scope unless it is loaded hidden.

## Limits

- **One Intel Mac, one macOS version.** arm64 was only linked and read, not run under dyld with these probes. The arm64 images have the same header flags, bind kinds and export tries.
- **Stand-ins, not BLASius.** The libraries are small probes, plus BLASius's own redirect header and override source compiled for Mach-O. BLASius itself has been built and run on an Intel Mac since (macOS 15.8.5).
- The *measured* rows come from a different set of standalone probes, on a GitHub-hosted `macos-15` arm64 runner.

## Used by

- [ADR 0002: prefixed exports, with standard names in separate compat libraries](../adr/0002-prefixed-exports-with-compat-libraries.md), for the Mach-O strength of `libblasius_override`
- [ADR 0003: link-time-bound providers register a symbol table](../adr/0003-link-time-providers-register-a-symbol-table.md), for `weak_import` and `-force_load` on Mach-O
- [Adopting BLASius in a Consumer](../ADOPTING.md#10-macos), its macOS section
