<!-- SPDX-License-Identifier: Apache-2.0 -->
# macOS dyld override mechanics (arm64)

## Question

On Linux, a plain-named provider in `LD_PRELOAD`, or a strong definition anywhere earlier in global scope, overrides a library's weak `cblas_*` stubs. Which of that carries over to macOS arm64, where images bind two-level by default? Specifically: do weak definitions work as an override point, what do `DYLD_INSERT_LIBRARIES`, `__interpose` and `-flat_namespace` each override, how do System Integrity Protection (SIP) and the hardened runtime limit them, how do `@rpath` and `@loader_path` resolve for `dlopen`, and where do `dlopen` and `dlsym` differ from glibc in ways a provider loader depends on?

## System

- **Documentation:** the `dyld(1)`, `dlopen(3)`, `dlsym(3)`, `dlclose(3)` and `ld(1)` man pages; Apple's developer documentation on System Integrity Protection and on the hardened-runtime entitlements; an Apple developer forum answer on Accelerate's symbol names; the NumPy pull request that added Accelerate's new LAPACK interfaces (numpy#24053); LLVM and Clang for what the compiler emits.
- **Measurements:** standalone probes (no BLASius code) on GitHub-hosted Actions runners, images `macos-15` and `macos-26`: virtual machines on Apple M1 hardware, with SIP **disabled**; no physical Mac: macOS 15.8.2 arm64 with Xcode 16.4 (ld-1167.5), and macOS 26.7.2 arm64 with Xcode 26.6 (ld-1267, Clang 21). Providers: Accelerate, Homebrew OpenBLAS 0.3.34, the scipy-openblas32/64 macOS arm64 wheels. Pythons: the Xcode command-line tools `/usr/bin/python3` (3.9), Homebrew 3.13, python.org 3.14, a python.org framework build of 3.13, a python-build-standalone 3.13 (as installed by uv), and conda-forge 3.14.

## Method

Behaviour was first collected from the documentation above. The measurements below were then run on both macOS versions with standalone probes, not BLASius code (they are the measurements of [macOS arm64 smoke test of provider assumptions](macos-arm64-smoke.md); the rows used here are summarised).

- **Weak stub against an inserted provider.** A `libstub.dylib` defining a weak `cblas_ddot` that returns a marker value. Three Consumers: one linking `libstub.dylib`, one with the stub compiled into the executable, and the same exported with `-export_dynamic`. Three inserted dylibs: a strong `cblas_ddot` only; a strong `cblas_ddot` plus one unrelated dummy weak definition (which sets `MH_WEAK_DEFINES` in its header); and an `__interpose` shim that links `libstub.dylib`. Each Consumer ran with each dylib in `DYLD_INSERT_LIBRARIES`, then with `DYLD_PRINT_BINDINGS=1`, and the header flags (`otool -hv`) and `cblas_ddot` fixups (`dyld_info -fixups`) were recorded.
- **Accelerate names.** `dlopen` of `/System/Library/Frameworks/Accelerate.framework/Accelerate`, then `dlsym` of `cblas_dgemm`, `cblas_dgemm$NEWLAPACK`, `cblas_dgemm$NEWLAPACK$ILP64`, `dgesv_`, `dgesv$NEWLAPACK` and `dgesv$NEWLAPACK$ILP64`, each called and checked; `dyld_info -exports` counts; `dlsym` for `LAPACKE_*` names in each family, through the handle and `RTLD_DEFAULT`.
- **Pythons.** For each interpreter: `codesign -d --entitlements -`, whether `DYLD_INSERT_LIBRARIES` reaches it directly and through `/usr/bin/env` or `/bin/sh -c`, `sys.getdlopenflags()`, `ctypes.DEFAULT_MODE`, and `dlsym(RTLD_DEFAULT, "cblas_ddot")` before any import.
- **Install-name matching.** An extension module that depends on `@rpath/libblasius.0.1.dylib` and has no `LC_RPATH`, imported with no preload, after `ctypes.CDLL(<absolute path>, RTLD_LOCAL)`, and after the same with `RTLD_GLOBAL`; then `dlsym(RTLD_DEFAULT, …)` for the preloaded library's names.
- **Two-level isolation.** A provider calling its own exported `LAPACKE_dgeqrf_work` and internal names, loaded `RTLD_LOCAL` while a library exporting the same names (weak or strong, linked or `dlopen`ed `RTLD_GLOBAL`) is in the process; built two-level, `-interposable` and `-flat_namespace`; then the real providers with stub stand-ins for all 2626 plain and `_64` BLASius names, an all-names intruder, a second OpenBLAS copy, and rotation with 8 callers.

## Results

### Weak definitions under the two-level namespace

- Clang lowers `__attribute__((weak))` on a definition to a global symbol with `.weak_definition`, a weak *definition*, distinct from `weak_import`, which is a weak *reference*.
- The static linker routes every call to an exported weak definition through a stub with weak binding, even within the same image. With chained fixups this is an ordinary bind with the special weak-lookup library ordinal. Measured: all three Consumers, including the one with the stub compiled into the executable, carry a `<weak-def-coalesce>` bind for `cblas_ddot`. So exported weak stubs are always resolved by dyld at load time.
- dyld resolves a weak-lookup bind by weak-definition coalescing. It walks the loaded images in load order, considers **only images whose header has `MH_WEAK_DEFINES` and that were not opened `RTLD_LOCAL`**, takes the first definition found, and lets a later non-weak definition replace a weak one.
- So a provider displaces a weak stub at load time only if it exports a strong definition of the same name, its header has `MH_WEAK_DEFINES` (it exports at least one weak definition of its own), and it is loaded at launch or `dlopen`ed without `RTLD_LOCAL` before the bind is resolved. Ordinary BLAS dylibs export only strong API names.
- `ld(1)` documents `-warn_weak_exports` and `-no_weak_exports`, because weak exports cost dyld extra work at launch.

| Inserted dylib (measured, all three Consumers, both macOS versions) | Result |
|---|---|
| none | weak stub |
| strong `cblas_ddot` only (no `MH_WEAK_DEFINES`) | **weak stub: no override** |
| strong `cblas_ddot` plus one dummy weak definition | **provider wins**; `DYLD_PRINT_BINDINGS` shows the weak-def lookup choosing it |
| `__interpose` shim | **interposed** |

The real providers (Homebrew OpenBLAS and both scipy-openblas wheels) all set `MH_WEAK_DEFINES`, but their weak names are toolchain runtime only (`___emutls_get_address`, `___emutls_register_common`, and `___gcc_nested_func_ptr_*` for Homebrew), with no BLAS or LAPACK name.

### Link-time precedence (documentation, not measured)

- A regular definition from an object file, weak or not, beats a definition seen in a dylib. If the archive member holding weak stubs is pulled into a link, it wins over a strong `cblas_*` in a linked provider dylib, and only load-time coalescing applies after that.
- Between two dylibs, a non-weak export beats a weak one. A Consumer linked against both a weak-stub dylib and a strong provider dylib binds two-level directly to the provider.

### `DYLD_INSERT_LIBRARIES`, `__interpose` and `-flat_namespace`

- **`DYLD_INSERT_LIBRARIES`** loads the listed dylibs right after the main executable, before its dependents. `dyld(1)` points anyone who wants to *substitute* a library to `DYLD_LIBRARY_PATH` or `DYLD_FRAMEWORK_PATH` instead. A two-level bind names its library, so an inserted dylib never displaces it. It wins only where dyld searches by load order: flat lookups, weak coalescing (with `MH_WEAK_DEFINES`), `dlsym(RTLD_DEFAULT, …)`, and as the vehicle for `__interpose`. `@loader_path` and `@rpath` are not expanded inside it, so entries must be absolute paths. `DYLD_FORCE_FLAT_NAMESPACE` is not listed in the current `dyld(1)`.
- **`__interpose`** places `{replacement, replacee}` pairs in a `__DATA,__interpose` section; on arm64e the pointers are signed. dyld honours the pairs only from dylibs loaded at launch (inserted or linked) that are not in the shared cache. Main executables, bundles and `dlopen`ed dylibs do not count. dyld then redirects every bind whose target is the replacee, in every image except the interposing dylib, which can still call the original. Restricted processes do not get interposing at all. It redirects only calls that go through a dyld bind; hidden symbols and direct calls inside an image are not reached unless that image was linked `-interposable` (`ld(1)`). Measured: the `DYLD_INTERPOSE` macro's header is not in the SDK, so the macro had to be written out.
- **`-flat_namespace`** is a link-time property of the *referencing* image: no library is recorded, and dyld searches all images in load order (`ld(1)`). A Consumer linked flat is overridden by an inserted provider, because inserted dylibs load first, but that needs the Consumer to opt in at build time. Measured: flat-namespace providers were captured by globals in every case, while two-level and `-interposable` providers kept their own calls against strong or weak globals, linked or `dlopen`ed `RTLD_GLOBAL`.
- Measured: a provider that weakly defines its own API names is captured by weak globals (not by strong ones), even when opened `RTLD_LOCAL`, because weak coalescing ignores which image asked.

### SIP, restricted processes and the hardened runtime

- With SIP enabled, `DYLD_*` variables are ignored for SIP-protected binaries (`dyld(1)`) and purged when a protected process is launched (Apple's SIP guide). Protected locations include `/bin`, `/sbin`, `/usr` (except `/usr/local`) and `/System`. A restricted process also removes `DYLD_*` from the environment it passes to children. So `/usr/bin/python3`, `/bin/sh`, `/bin/bash`, `/usr/bin/env` shebangs and `make` from `/usr/bin` drop `DYLD_INSERT_LIBRARIES` and `DYLD_LIBRARY_PATH` before the real program runs, even when that program is not protected. **Only `DYLD_*` keys are removed**; other variables, such as `BLASIUS_DENSE_PROVIDER`, survive.
- Under the hardened runtime, `DYLD_*` variables are read only with the `com.apple.security.cs.allow-dyld-environment-variables` entitlement, and an injected or `dlopen`ed library from another team needs `com.apple.security.cs.disable-library-validation`. Library validation therefore also limits providers that a hardened host loads by path.
- `dlopen(3)`: a set-uid, set-gid or entitlement-signed main executable ignores all environment variables and accepts only full paths.
- `ld(1)`: Apple-silicon binaries are ad-hoc signed by the linker by default, so locally built providers load in hosts that are not hardened.

| Python (measured) | Signing | Relevant entitlements | `DYLD_INSERT_LIBRARIES` (SIP off) |
|---|---|---|---|
| Xcode command-line tools `/usr/bin/python3` 3.9 | Apple, not hardened | none | an arm64e platform binary: an arm64 inserted dylib aborts the launch; with SIP on, the `/usr/bin` path strips `DYLD_*` |
| Homebrew 3.13 | ad-hoc | none | honoured |
| python.org 3.14, and a python.org framework build of 3.13 | hardened runtime, team-signed | `allow-dyld-environment-variables`, `disable-library-validation` | honoured |
| python-build-standalone 3.13 | ad-hoc, linker-signed | none | honoured |
| conda-forge 3.14 | ad-hoc | none | honoured |

- Every Python reports `sys.getdlopenflags() == RTLD_NOW`, with neither `RTLD_LOCAL` nor `RTLD_GLOBAL`, so extension modules load **global** on dyld. `ctypes.DEFAULT_MODE` is `RTLD_LOCAL`.
- In every Python except conda-forge's, `dlsym(RTLD_DEFAULT, "cblas_ddot")` already resolves before any import, to Accelerate's legacy `libBLAS.dylib`, which the interpreter's system frameworks pulled in.

### `@rpath`, `@loader_path` and leaf names for `dlopen`

- `dyld(1)`: `@loader_path/` is the directory of the image that contains the load command; `@rpath/` is tried with each entry of the run-path list, built from the `LC_RPATH` commands along the dependency chain, and those entries may themselves start with `@loader_path/`.
- For `dlopen`, the loader is the image that called `dlopen`: `@loader_path` expands against it, and `@rpath` tries its `LC_RPATH` entries, then the main executable's. When the loader is linked statically into a Consumer (a Python extension module, say), a bundled provider has to be addressed relative to that image or through an `LC_RPATH` the Consumer adds.
- A leaf name with no slash is searched in `DYLD_LIBRARY_PATH`, then the caller's and main executable's `LC_RPATH` entries, then the current directory (unrestricted processes only). `dyld(1)` says binaries built from late 2023 onward have no default `DYLD_FALLBACK_LIBRARY_PATH`, so `/usr/local/lib` is not searched and `/opt/homebrew/lib` never was. Registry candidates need absolute paths or `@rpath`/`@loader_path` forms. Measured: Homebrew OpenBLAS is keg-only at `/opt/homebrew/opt/openblas/lib/libopenblas.dylib`.
- OS dylibs, Accelerate included, live in the dyld shared cache and are not on disk, so `stat()` cannot preflight them (`dlopen(3)`). Probe with `dlopen` of the full framework path.
- Measured, both macOS versions, in five of the Pythons: an extension that depends on `@rpath/libblasius.0.1.dylib` with no `LC_RPATH` fails to import with no preload, and imports after `ctypes.CDLL(<absolute path>, RTLD_LOCAL)`: dyld matches the loaded image by install name. The preloaded library's names stay out of global scope with `RTLD_LOCAL`, and are global with `RTLD_GLOBAL`.

### `dlopen`, `dlsym` and `dlclose` against glibc

| Topic | macOS dyld | glibc |
|---|---|---|
| Neither `RTLD_LOCAL` nor `RTLD_GLOBAL` given | **`RTLD_GLOBAL`** (`dlopen(3)`) | `RTLD_LOCAL` |
| `RTLD_LOCAL` scope | hides **only the top-level image**; its dependencies load global. A later `dlopen` of the same image without `RTLD_LOCAL` un-hides it | covers the dependency tree |
| `RTLD_LAZY` / `RTLD_NOW` | **no effect** with chained fixups (the default since macOS 12); everything binds at load (`dlopen(3)`) | meaningful |
| `RTLD_NODELETE` | supported | supported |
| `RTLD_FIRST` (Apple only) | `dlsym` on the handle searches only that image (`dlopen(3)`) | n/a |
| Pseudo-handles | `RTLD_NEXT` is `(void*)-1`, **`RTLD_DEFAULT` is `(void*)-2`**, `RTLD_SELF` `(void*)-3`, `RTLD_MAIN_ONLY` `(void*)-5` | `RTLD_DEFAULT` is `0` |
| `dlsym(NULL, …)` | **fails** with "invalid handle"; `NULL` is not a pseudo-handle (`dlopen(NULL, …)`, by contrast, returns an `RTLD_DEFAULT`-like handle) | same as `RTLD_DEFAULT` |
| `dlsym(RTLD_DEFAULT, …)` | every image in load order **except `RTLD_LOCAL` ones** (`dlsym(3)`) | global scope |
| Symbol name | the C name; dyld adds the leading `_`. Every other character, **`$` included, passes through** (`dlsym(3)`) | verbatim |
| `dlclose` | never unloads images linked by the main executable, shared-cache dylibs (Accelerate), dylibs with thread-local variables, or Objective-C dylibs (`dlclose(3)`) | unloads at refcount zero unless `RTLD_NODELETE` |
| Hidden from `dlsym` | images linked `-no_dynamic_access` (`ld(1)`) | n/a |

### Accelerate's `$` names

- Accelerate on macOS 13.3 and later ships three interface sets: LP64 legacy (LAPACK 3.2.1), LP64 new (LAPACK 3.9.1, selected by `ACCELERATE_NEW_LAPACK`) and ILP64 new (also `ACCELERATE_LAPACK_ILP64`). Their symbols carry the suffixes `$NEWLAPACK` and `$NEWLAPACK$ILP64` (numpy#24053; Apple's forum answer confirms names such as `_cblas_sgemm$NEWLAPACK$ILP64` are public API). Unsuffixed `cblas_dgemm` is the legacy entry point.
- Measured on both macOS versions: `dlsym` finds all six names listed under Method, and `dgemm` and `dgesv` give correct results through each pointer. `libBLAS` has 310 `$NEWLAPACK` and 310 `$NEWLAPACK$ILP64` exports on macOS 15 (326 each on macOS 26); `libLAPACK` has 2054 of each.
- Measured: Accelerate exports **no `LAPACKE_*` symbol** in any family, and has no `lsame$NEWLAPACK`, only the legacy `lsame_`.

## Conclusion

- **Weak symbols are not a general override mechanism on macOS.** Weak-definition coalescing consults only images with `MH_WEAK_DEFINES`, and ordinary BLAS dylibs don't set it for their API names. A strong-only provider does not override a weak stub; one with any weak definition does. The Linux pattern "preload a strong `cblas_*` and the weak stub loses" does not carry over.
- **`DYLD_INSERT_LIBRARIES` does not override two-level binds.** It affects flat lookups, weak coalescing, `dlsym(RTLD_DEFAULT)` and `__interpose` only.
- **`__interpose` is the only preload-style mechanism that reliably redirects calls under the two-level namespace**, and only from dylibs loaded at launch, outside restricted processes.
- **SIP and the hardened runtime make every `DYLD_*` route fragile**, while non-`DYLD_` environment variables survive. Selecting the provider through BLASius's own configuration is therefore the dependable override on macOS, and loader-level override can't be relied on for ordinary providers.
- **A provider loader on macOS must** pass `RTLD_LOCAL` explicitly, use pseudo-handles rather than `NULL`, accept `$` in Symbol mangling data, search for providers by absolute or `@rpath` path, and never probe for providers through `RTLD_DEFAULT`, where Accelerate's legacy CBLAS is already present in most Pythons.
- **Accelerate cannot serve LAPACKE natively**: it needs an Adapter, which must also supply its own `LAPACKE_lsame`.
- A provider that exports a weak definition of a CBLAS/LAPACKE name can be captured by weak globals despite `RTLD_LOCAL`, so such providers are worth a warning, like flat-namespace providers.

## Limits

- **SIP was disabled on every machine measured here.** Stripping of `DYLD_*` by protected binaries is stated from the documentation and the signing data, not observed; through `/usr/bin/env` and `/bin/sh -c` every insertion aborted on the arm64e system binary instead.
- **Not measured:** link-time precedence with Apple's linker; `@rpath` or `@loader_path` in `DYLD_INSERT_LIBRARIES`; `DYLD_FORCE_FLAT_NAMESPACE` and `ld -force_flat_namespace`; library validation blocking a provider in a hardened host that lacks `disable-library-validation`.
- macOS on x86_64 was not covered here. A later run on an Intel Mac ([Consumer capture on macOS](macos-consumer-capture.md)) found that a provider with `MH_WEAK_DEFINES`, `dlopen`ed after a Consumer has bound, takes only new weak binds, and that `__interpose` in a `dlopen`ed image has no effect.

## Used by

- [ADR 0002: prefixed exports, with standard names in separate compat libraries](../adr/0002-prefixed-exports-with-compat-libraries.md), its macOS consequences
- [ADR 0007: default search is baseline-first, and `auto` is an opt-in](../adr/0007-default-search-is-baseline-first-with-auto-opt-in.md)
- [Exported names: plain or prefixed](exported-names.md), for its Mach-O inferences
