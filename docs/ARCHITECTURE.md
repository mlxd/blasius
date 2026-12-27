# Architecture

How BLASius is built: what it exports, how a call reaches a provider, and the parts that
load, configure and swap providers. It is for contributors, and for anyone who wants to know what
happens under a call. You don't need it to use BLASius: that is [USAGE.md](USAGE.md). The
[ADRs](adr.md) say why BLASius is this way, and the [internals reference](internals/index.md)
covers the source file by file.

| To learn | Read |
|---|---|
| what BLASius is, on one screen | §1 and §2 |
| which names each library exports, and what a call binds to | [§3.1](#31-what-libblasius-exports) to [§3.4](#34-ld_preload-and-link-time-override) |
| what one call does, step by step | [§3.5](#35-runtime-path-dispatchtable) and [§3.6](#36-resolution-order-summarised) |
| which files are generated, and from what | [§4](#4-the-generated-api-surface) |
| how loading, configuration, errors and threads work | [§5](#5-symbol-mangling) and [§6](#6-runtime-components) |
| what differs per platform, and what is left out | [§7](#7-platform-notes) and [§8](#8-deliberate-limitations) |
| what an install holds | [§9](#9-installation-and-consumption) |
| why a choice was made | [§10](#10-design-rationale-index), then its ADR |

## 1. What BLASius is

BLASius is a **dispatch layer for BLAS and LAPACK**, exposed through the C interface
(`cblas.h` conventions) and the Fortran BLAS and LAPACK names. A Consumer links against BLASius once and gets:

- a working BLAS with no configuration (the Default search ends at the Shipped baseline),
- a provider that can be changed per process and at run time, without recompiling, through the
  environment, a configuration file or code (and, as an opt-in, `LD_PRELOAD`; see §3.4),
- one set of names over providers that spell theirs differently
  (`scipy_`-prefixed wheels, `64_`-suffixed ILP64 builds, unmangled MKL, …),
- LP64 (32-bit indices) and ILP64 (64-bit indices) at the same time.

BLASius runs on the **CPU only**. It has two Surfaces: dense (CBLAS, LAPACKE and the Fortran BLAS
and LAPACK names) and a small sparse one of its own ([SPARSE.md](SPARSE.md)). It
exports **prefixed names, with the standard names in separate compat libraries**
(ADR 0002). There is no GPU surface; [GPU_SPARSE.md](GPU_SPARSE.md) has the design for one.

## 2. Layer map

```
                consumer code
                     │  source: cblas_dgemm(...) / cblas_dgemm_64(...)
                     │  object: blasius_cblas_dgemm / blasius_cblas_dgemm_64
┌────────────────────▼─────────────────────────────────────────────┐
│  API surface (strong, prefixed) src/mgr/{cblas,lapacke}_stubs.cpp│
│  (142 CBLAS + 2483 LAPACKE) × {LP64, ILP64} = 5250 symbols,      │
│  generated from include/blasius/*_functions.inc;                 │
│  public header: include/blasius/blasius.h (maps source names     │
│  onto the prefixed symbols)                                      │
│  Fortran names: 2089 × 2 = 4178 more (§4.4)                      │
└────────────────────┬─────────────────────────────────────────────┘
                     │  one indexed load per call
┌────────────────────▼─────────────────────────────────────────────┐
│  DispatchTable (runtime half)          src/mgr/dispatch_table.*  │
│  per-width provider slots, symbol cache, lazy default loading    │
├──────────────┬──────────────────────┬────────────────────────────┤
│ symbol       │ provider registry    │ DLMgr                      │
│ mangler      │ (default candidates) │ (dlopen/dlsym/dlclose)     │
│ symbol_      │ src/providers/       │ src/mgr/dynamic_loader.*   │
│ modifer.*    │ registry.*           │ + dl.hpp                   │
├──────────────┴──────────────────────┴────────────────────────────┤
│ config: resolver + generated presets     src/config/ presets/    │
│ utils: Status/logging/macros             src/utils/              │
└───────────────────────────────────────────────────────────────────┘
                     │ dlopen + dlsym(mangled name)
              ┌──────▼───────┐
              │ provider .so │  Shipped baseline / OpenBLAS / netlib / MKL / …
              └──────────────┘
```

## 3. Exports and binding

_The decision is ADR 0002 ([prefixed exports, with standard names in separate compat
libraries](adr/0002-prefixed-exports-with-compat-libraries.md)); this section describes
how it is built._

### 3.1 What `libblasius` exports

`libblasius` exports **only prefixed names**, all strong:

| Width | CBLAS | LAPACKE |
|-------|-------|---------|
| LP64 (32-bit indices) | `blasius_cblas_dgemm` | `blasius_LAPACKE_dgesv` |
| ILP64 (64-bit indices) | `blasius_cblas_dgemm_64` | `blasius_LAPACKE_dgesv_64` |

and 2089 Fortran BLAS and LAPACK routines (ADR 0014) as `blasius_dgemm_` (LP64) and
`blasius_dgemm_64_` (ILP64),
plus the configuration, Swap, introspection and thread-control functions of
`blasius_runtime.h` and the sparse surface, all named `blasius_*`. No `cblas_*`,
`LAPACKE_*` or plain Fortran name leaves the library. The linker export lists ([cmake/blasius.map](../cmake/blasius.map), [cmake/blasius.exp](../cmake/blasius.exp))
allow `blasius_*` and nothing else, and the packaging test checks the result with
`nm -D --defined-only`.

Two measured facts decided this (ADR 0002). A Consumer whose object holds *dynamic*
references to unprefixed names is bound by loader scope order, so a preload or any
provider already in global scope takes those calls and BLASius configuration cannot
stop it. And unprefixed BLASius names in global scope capture providers: OpenBLAS bound
1205 of its own symbols to them. Keeping the standard names out of `libblasius` removes
both hazards for every Consumer that does not ask for them.

The stub name is built in one place, `BLASIUS_LP64_STUB_NAME` / `BLASIUS_ILP64_STUB_NAME`
in [stub_dispatch.hpp](../src/mgr/stub_dispatch.hpp), and the header builds the same
spelling.

### 3.2 The two binding axes

A call's path depends on two independent choices (terms in
[GLOSSARY.md](../GLOSSARY.md)):

| Axis | Chosen | Values |
|------|--------|--------|
| **Consumer reference kind** | at the Consumer's build: header switch plus linked artifact | `prefixed`, `compat`, `compat64`, `override`, `direct` |
| **Binding mode** | at the provider: how BLASius obtains its entry points | runtime load, dynamic link, static link, preload |

The reference kind decides whether a call can skip BLASius. The Binding mode decides how
a dispatched call reaches its provider. The artifacts behind the reference kinds:

| Artifact | Contents | Reference kind it serves |
|----------|----------|--------------------------|
| `libblasius.so` (`BLASius::blasius`) | prefixed names, strong | `prefixed`: the default header |
| `libblasius_compat.a` (`BLASius::compat`) | hidden weak forwarders, standard name to prefixed stub, one archive member per routine; LP64 names plus `_64` | `compat`: stock-header objects; settled at static link time, so nothing can capture them |
| `libblasius_compat64.a` (`BLASius::compat64`) | the same with unsuffixed names taking 64-bit integers (and the `_64` names) | `compat64`: `-DMKL_ILP64`-style objects; cannot share a link with `compat` or `override` |
| `libblasius_fortran.a`, `libblasius_fortran64.a` (`BLASius::fortran`, `BLASius::fortran64`) | `compat` and `compat64` for the plain Fortran names, `dgemm_` | the same two, for Fortran objects |
| `libblasius_override.so` (`BLASius::override`) | shared weak forwarders, `-fno-plt`; LP64 names plus `_64`, no unsuffixed-ILP64 variant | `override`: a preload or an earlier provider wins at zero cost |
| `libblasius_scipy_lp64.so`, `libblasius_scipy_ilp64.so` | the names the NumPy and SciPy wheels look for (`scipy_dgemm_`, `scipy_cblas_dgemm`; `scipy_dgemm_64_`, `scipy_cblas_dgemm64_`), one jump each to the prefixed name; Linux wheel only | none: `import blasius.dropin` opens them for objects that never heard of BLASius ([DROP_IN.md](DROP_IN.md), ADR 0017) |
| `blasius/dropin/lib{blas,cblas,lapack,lapacke}{,64,64_}.so.3` | the names a distribution's libraries have, one jump each; Linux only | none: a program finds them through `LD_LIBRARY_PATH` ([DROP_IN_SYSTEM.md](DROP_IN_SYSTEM.md), ADR 0018) |

`direct` is a Consumer linked straight to a provider's own standard names (provider ahead
on the link line), a deliberate Bypass.

All are generated from the same `.inc` tables as the stubs (one tiny source per
routine for the archives, one translation unit for each shared library; see
[src/compat/](../src/compat/CMakeLists.txt)), so a standard name cannot forward to a stub
that does not exist. `override` is versioned in lockstep with `libblasius`
(`libblasius_override.so.0.N`) and exists only for a shared `libblasius`. On Mach-O the
`compat` forwarders are private-extern, and `override`'s forwarders are weak unless
`src/compat/override.c` is compiled with `BLASIUS_OVERRIDE_MACHO_STRONG`, which has not been
tested (ADR 0002).

Each of the five that a Consumer links for the standard names carries a CMake interface property,
`BLASIUS_UNSUFFIXED_WIDTH` (`LP64` for `compat`, `fortran` and `override`, `ILP64` for `compat64`
and `fortran64`), declared a compatible interface
property: a target that links both widths fails when CMake generates the build, rather than
letting the first definition win silently.

Two more artifacts move code that *cannot* be relinked onto the prefixed names, both
generated from the tables: `blasius/redirect.h` (`#pragma redefine_extname`, force-included
before a stock header; spells Mach-O's leading underscore itself, honours `BLASIUS_ILP64`)
and `blasius-redirect.syms` (an `objcopy --redefine-syms` map for an already compiled
object; ELF spelling, prefix both columns with `_` for Mach-O).

**`blasius_check_names(<target>)`** ([cmake/BLASiusCheckNames.cmake](../cmake/BLASiusCheckNames.cmake))
is the post-link guard. A shared or module library that was compiled against a stock
header and linked only `BLASius::blasius` leaves `cblas_dgemm` undefined and still links;
the loader later binds it to whatever exports the name, or it fails on the first call.
The check runs `nm` on the finished object and fails the build when a standard CBLAS or
LAPACKE name (the exact list is `blasius-redirect.syms`) is still undefined and neither
`compat`, `compat64` nor `override` was linked. It deletes the output on failure so the
next build links and checks again. It warns when a target links `compat` together with a
static archive that defines standard names, a link-time Bypass the run-time scan cannot see.
It is attached automatically to every shared and module library in the build that links
`BLASius::blasius` (a target outside the directory that found the package gets the check as
a sibling target in `ALL`, because CMake only lets a directory add post-build commands to its
own targets). Opt out for the build with `-DBLASIUS_CHECK_NAMES=OFF`, or for one target with
`set_property(TARGET t PROPERTY BLASIUS_CHECK_NAMES OFF)`.

### 3.3 The header switches

[include/blasius/blasius.h](../include/blasius/blasius.h) maps the names a Consumer writes
onto the symbols its object references. Two independent switches, defined before the
include:

| Names switch | What a source-level `cblas_dgemm` references |
|---|---|
| default | `blasius_cblas_dgemm`, through an asm label. Nothing can capture it |
| `BLASIUS_PREFIXED` | nothing: only the `blasius_*` spellings are declared, so the header can share a translation unit with a stock `cblas.h` / `lapacke.h` |
| `BLASIUS_COMPAT` | the unprefixed `cblas_dgemm`; the Consumer links `compat` (or another provider of the standard names) |

| Width switch | What the unsuffixed names take |
|---|---|
| default | LP64: 32-bit integers |
| `BLASIUS_ILP64` | 64-bit integers: `cblas_dgemm` becomes `blasius_cblas_dgemm_64` (or, with `BLASIUS_COMPAT`, the unprefixed name of `compat64`) |

The `_64`-suffixed spellings always take 64-bit integers.

**Asm labels.** The header declares `cblas_dgemm` with
`__asm__(__USER_LABEL_PREFIX__ "blasius_cblas_dgemm")`, so the compiler emits the prefixed
symbol (Mach-O's leading underscore comes from `__USER_LABEL_PREFIX__`). A label names a symbol and
holds no instruction, so it works on any processor
([ADR 0020](adr/0020-fortran-entry-points-are-typed-functions.md) has the alternatives). On a compiler
without asm labels (anything that is neither GCC nor Clang) the header includes
`blasius_name_macros.h` instead: one object-like
macro per name, `#define cblas_dgemm blasius_cblas_dgemm`. The choice is made by compiler
detection, not by a user macro (`BLASIUS_FORCE_NAME_MACROS` forces the macro path for the
header tests only). The macro file is generated by
[tools/gen_name_macros.py](../tools/gen_name_macros.py) from the `.inc` tables. The macro
path cannot share a translation unit with a stock header, which is what `BLASIUS_PREFIXED`
is for.

**Integer types.** `blasius_int` is `int`; `blasius_int64` is `int64_t`. A Consumer whose
other headers spell the 64-bit index `long long` defines `BLASIUS_INT64` before the include,
and a static assert rejects any type that is not signed and 64 bits wide. C uses `typedef`
and C++ `using`.

**`cblas_i?amax` return width.** Some providers return a 32-bit `int` where BLASius
dispatches `size_t`. LP64 stubs therefore always truncate the provider's result to
`(size_t)(uint32_t)r`, which is correct for every provider because an LP64 `N` is at most
`INT_MAX`; ILP64 stubs pass the result through. No provider property and no branch is
involved.

### 3.4 `LD_PRELOAD` and link-time override

Preload override is a configuration choice, not a property of the exported names. The
`preload` provider source takes the Active provider from preloaded objects, through
dispatch, at the cost of any dispatched call ([FAILURES.md](FAILURES.md#known-limitations)).
Which sources are compiled in is a CMake option (`BLASIUS_PRELOAD_SOURCES`); at run time `preload = named | global | named,global |
none`, default `named`. A Slot uses the source only when its `provider` selects it (the
word `preload`, or `binding=preload`); it then resolves, per width at prepare, to one
preloaded object that is prepared and published like any provider (Binding mode
`preload`), with width and mangling from a preset matched on the object or from
configuration (`src/mgr/preload_source.hpp`, [CONFIGURATION.md](CONFIGURATION.md#ld_preload)). A zero-cost
override instead needs a Consumer with dynamic standard-name references (`override`, or
a provider earlier on the link line).

### 3.5 Runtime path (DispatchTable)

Each dispatched routine has a dense index (`detail::DenseRoutine`, expanded from the
`.inc` tables, CBLAS then LAPACKE). When a stub executes
(`detail::stubTarget`, [stub_dispatch.hpp](../src/mgr/stub_dispatch.hpp)) it:

1. Loads (acquire) the thread generation, for the comparison in step 3.
2. Loads (acquire) the Slot's pointer to the Active provider's symbol table.
3. Compares the generation with this thread's copy; a mismatch runs `syncThreadCount`
   (§6.5).
4. Loads (acquire) the table entry at the routine's index.
5. Calls through it.

Only a null table or a null entry leaves that path (`detail::resolveStubSlow`):

- If the Slot has no Active provider, the **lazy** Default search runs through the
  same prepare-then-publish path as an explicit Swap, under the width's lock (so
  concurrent first calls run it once):
  - the Slot's configuration resolves (Application override, environment, config
    file, Consumer default; see §6.3) and a configured `provider` wins;
  - otherwise Default search runs: the Baseline provider (the resolved `baseline=`,
    else the Shipped baseline), then the Shipped baseline (see
    [PROVIDERS.md](PROVIDERS.md)). Nothing else is probed.
- The entry is filled with a CAS from null and never changes once filled. The pointer is
  the first of these that exists:
  1. the Active provider's own routine: the base name mangled per the provider's
     convention (`cblas_dgemm` → e.g. `scipy_cblas_dgemm64_`), resolved with `dlsym`;
  2. an Adapter entry over the Active provider's Fortran symbols, where the provider's
     facts call for one ([PROVIDERS.md](PROVIDERS.md));
  3. for a Gap, the Baseline provider's routine, logged once as a Warning (ADR 0008).

What happens when none exists depends on what the routine can report:

- **No provider at all** at the width: an Error is logged and the call aborts.
- **An Unserved routine** (neither the Active nor the Baseline provider has it): a LAPACKE
  routine that returns `info` returns `BLASIUS_LAPACK_INFO_UNSERVED`, and a Fortran one with an INFO
  argument stores it there unless `fortran.unserved = abort`. Any other logs an
  Error and aborts, because a CBLAS call has no way to return an error.
- **`on_missing = abort`**: every Gap aborts, whatever the Baseline provider has. Sparse follows
  it unless `sparse.on_missing` is set ([Sparse Surface](internals/sparse.md)).

[FAILURES.md](FAILURES.md) describes the same outcomes from the Consumer's side.

### 3.6 Resolution order, summarised

| Priority | Mechanism | Configured by |
|----------|-----------|---------------|
| 1 | Bypass: standard-name references bound straight to a provider (`direct` or `override`) | linker order / `LD_PRELOAD`; BLASius never sees these calls |
| 2 | Application override; after the Slot has resolved, a Swap | `blasius_set_provider` in code (inside the library, `DispatchTable::swap(cfg)`) |
| 3 | Environment, then config file, then Consumer default | the `BLASIUS_DENSE_*PROVIDER` variables, `blasius.toml`, code |
| 4 | Default search | the Baseline provider, then the Shipped baseline |
| 5 | none found | an Error is logged, and the first dispatched call aborts |

Rows 2 to 5 apply to every call that reaches a stub (`prefixed` and `compat` Consumers,
and `override` Consumers whose forwarders were not preempted).

## 4. The generated API surface

### 4.1 X-macro tables

Two generators parse the reference headers in `include/ref_headers/` and emit one X-macro table
each, with one entry per prototype:

| Generator | Source | Output | Entries |
|-----------|--------|--------|---------|
| [tools/gen_cblas_inc.py](../tools/gen_cblas_inc.py) | `include/ref_headers/cblas.h` | `include/blasius/cblas_functions.inc` | 142 |
| [tools/gen_lapacke_inc.py](../tools/gen_lapacke_inc.py) | `include/ref_headers/lapacke.h` | `include/blasius/lapacke_functions.inc` | 2483 (high-level + `_work`) |

```c
BL_FN(double, cblas_ddot,
      (const BLASIUS_INT N, const double* X, const BLASIUS_INT incX,
       const double* Y, const BLASIUS_INT incY),
      (N, X, incX, Y, incY))
```

Rewrites applied by the generators:

| Reference type | Emitted as | Why |
|----------------|-----------|-----|
| `int` / `lapack_int` / `lapack_logical` (indices, sizes, increments, leading dims) | `BLASIUS_INT` | switched per index-width expansion |
| `enum CBLAS_*`, `matrix_layout` | `int` | ABI-identical; keeps the tables header-free; **never widens** with index width |
| `CBLAS_INDEX` (i?amax returns) | `size_t` | matches OpenBLAS/scipy-openblas |
| `lapack_complex_float/double` (values and pointers) | `blasius_complex_float/double` | POD structs, laid out as C99 `_Complex`, and passed and returned alike on SysV x86-64 / AArch64 (see [blasius_types.h](../include/blasius/blasius_types.h)) |
| `LAPACK_?_SELECT*` callbacks | `blasius_select_fn` | pointer register class is what matters at the call boundary |
| `cblas_xerbla` | _excluded_ | varargs cannot be forwarded through a fixed-signature stub |

The tables, and everything generated from them, are large, so the repository holds the generators and
not their output. [tools/generate_sources.py](../tools/generate_sources.py) writes it to
`<build>/generated/`, laid out like the source tree, each time CMake configures
([BlasiusGeneratedSources.cmake](../cmake/BlasiusGeneratedSources.cmake)). It runs at configure time
because CMake itself reads the tables, for the pinned-table hash and the compat libraries. An
installed BLASius has the generated files. The outputs that stay in the repository are listed in
[DEVELOPMENT.md](DEVELOPMENT.md#generated-files).

### 4.2 Dual expansion

`cblas_stubs.cpp` and `lapacke_stubs.cpp` each include their table twice:

| Expansion | `BLASIUS_INT` | Exported names | Table slot |
|-----------|--------------|----------------|------------|
| LP64 | `int` | `blasius_cblas_ddot`, `blasius_LAPACKE_dgesv` | `IndexWidth::LP64` |
| ILP64 | `std::int64_t` | `blasius_cblas_ddot_64`, `blasius_LAPACKE_dgesv_64` | `IndexWidth::ILP64` |

The ILP64 type is `std::int64_t`, the type the public header's default `blasius_int64` is,
so a Consumer's pointer call of the header's type passes Clang's UBSan
`function` check. Each stub TU includes `blasius.h`, so a definition that drifts from its
declaration does not compile. The stub's own call into the provider, whose spelling of the
index BLASius cannot know, runs with that check off (`ProviderFn`, `stub_dispatch.hpp`).

The ILP64 names follow the **LAPACK 3.12 "64" API** convention, behind the `blasius_`
prefix. Note the distinction: that is the name *BLASius exports*; the name *resolved
inside the provider* is whatever the provider's convention dictates (e.g.
`scipy_cblas_ddot64_`, `scipy_LAPACKE_dgesv64_`), reconciled by the mangler.
(142 + 2483) × 2 widths = **5250 strong symbols**.

The stub body builds its dispatch signature directly from the entry's parameter list
(`using Sig = ret params;`), so a signature mismatch between the exported stub and the
dispatched pointer is impossible by construction. The shared resolve-or-abort helper
lives in [stub_dispatch.hpp](../src/mgr/stub_dispatch.hpp).

### 4.3 Public header

[include/blasius/blasius.h](../include/blasius/blasius.h) declares the whole
surface (both widths) plus the thread endpoints by expanding the same `.inc`
tables in declaration mode, so header and library cannot drift apart. The prefixed
spellings are always declared; the source-level spellings follow the switches of §3.3.
To share a translation unit with a provider's own `cblas.h`/`lapacke.h`, define
`BLASIUS_PREFIXED` and call the `blasius_*` names; in the default and `BLASIUS_COMPAT`
modes the declarations describe the same names as the stock header with different
(ABI-compatible) spellings, and compilers reject the mismatch.

Besides the two table generators above, five more read those tables for the C and C++ surface
(the CBLAS Adapter's generator, `tools/gen_cblas_adapter.py`, and the Fortran modules' of §4.5 read them too):
[tools/gen_name_macros.py](../tools/gen_name_macros.py) emits the macro fallback of §3.3,
[tools/gen_redirect.py](../tools/gen_redirect.py) the redirect header and objcopy map,
[tools/gen_int64_overloads.py](../tools/gen_int64_overloads.py) the table behind the
C++ wrapper's 64-bit pointer overloads (`blasius_int64_overloads.inc`: every routine
with an index-integer pointer, expanded by `blasius.hpp` into overloads that take
`long*` or `long long*`), [tools/gen_unserved_stubs.py](../tools/gen_unserved_stubs.py) the
stubs of Unserved LAPACKE routines (`src/mgr/generated/unserved_stubs.inc`), and
[tools/gen_dense_cpp.py](../tools/gen_dense_cpp.py) the
library's C++ view of the tables in `src/mgr/generated/`: the dense routine
index (`DenseRoutine`, `kRoutineNames`), each routine's C function type per index type
(`SignatureOf<R>::type<Int>`, `SignatureAt<R, W>`), and the LAPACKE rows the stubs expand,
without the two routines BLASius writes by hand. `SignatureOf` has one full specialization
per routine, so a lookup is an exact match rather than a scan over 2625 partial
specializations. The `generate_sources` test checks in the default test run that
every output is deterministic and is what the build has.

### 4.4 Fortran entry points

Everything about them comes from the declarations in Reference-LAPACK's `BLAS/SRC`, `SRC` and
`INSTALL`. A build needs none of those sources, because what it takes from them is committed:

- [tools/gen_fortran_names.py](../tools/gen_fortran_names.py) takes the routine names, result types and
  the position of INFO. It writes `include/blasius/fortran_functions.inc` (the public list) and the
  `FortranRoutine` index in `src/mgr/generated/`.
- [tools/gen_fortran_signatures.py](../tools/gen_fortran_signatures.py) `--record` takes the arguments, and
  writes them to `ext/ref-lapack.arguments`, a line per family of routines. In the build it makes
  `src/mgr/generated/fortran_signatures.inc` from that, one row per routine, and stops when the record
  and the public list do not hold the same routines and results.

[fortran_stubs.cpp](../src/mgr/fortran_stubs.cpp) turns each row into two functions, `blasius_dgemm_`
and `blasius_dgemm_64_` ([ADR 0020](adr/0020-fortran-entry-points-are-typed-functions.md)). Their lookup
is the C stubs' own (§3.5) over a second array of the Slot's symbol table, indexed by
`FortranRoutine`; a Gap there goes to the Baseline provider's Fortran routine. A row's kind says what
the call needs besides the arguments:

| Row | Routines | The stub |
|-----|----------|----------|
| `BL_FORTRAN_FN` | nearly all | adds a hidden length of 1 for each CHARACTER argument, whether or not the caller passed one |
| `BL_FORTRAN_TEXT` | six that take text of any length, such as `ilaenv`, and `chla_transtype` | declares the lengths and passes them on; `chla_transtype` has its result's address and length first |
| `BL_FORTRAN_INFO` | `?lasyf_aa`, `?lahef_aa` | adds an INFO of its own ahead of the length, because oneMKL has one there |
| `BL_FORTRAN_COMPLEX` | the six with a COMPLEX result | calls another routine: the dot products the provider's CBLAS, `cladiv` and `zladiv` its `sladiv` and `dladiv`. [fortran_complex.c](../src/mgr/fortran_complex.c) defines these in C, whose `_Complex` types are what gfortran and Flang return, and calls a C++ function for each |

They are ordinary C++ and C, so every Linux and macOS target has them (`cmake/BlasiusFortranNames.cmake`).

### 4.5 Fortran modules

[tools/gen_fortran_modules.py](../tools/gen_fortran_modules.py) writes four modules to
`<build>/generated/src/fortran/generated/`, which a Consumer compiles ([ADR 0016](adr/0016-fortran-modules-ship-as-source.md)):

- `blasius_config` and `blasius` are thin Fortran over the C names. Constants and settings come from
  the generated C headers, C prototypes from the `.inc` tables, and the calls on whole arrays from
  the generator's `OPS` table.
- `blasius_lp64` and `blasius_ilp64` hold one interface per row of the Fortran name table (§4.4). The
  argument types are read from Reference-LAPACK's declarations.

[BlasiusAddFortranModules.cmake](../cmake/BlasiusAddFortranModules.cmake) is the Consumer's side.

## 5. Symbol mangling

[symbol_modifer.{hpp,cpp}](../src/mgr/symbol_modifer.hpp) applies the convention
carried in the `ProviderConfig` candidate of the Slot's provider:

```
C-interface symbol : prefix + base_name + suffix
Fortran symbol     : prefix + base_name + "_" + suffix   (the default; see below)
```

The ILP64 naming question ("`_64` vs `64_` vs `scipy_…64_`?") is resolved by
**encoding conventions as preset data, not code**. The mangler only
concatenates; each artifact in
[presets/providers.toml](../presets/providers.toml) carries the correct prefix/suffix
pair (see [PROVIDERS.md](PROVIDERS.md)).

Fortran-symbol suffix placement is *not* uniform across providers (OpenBLAS
`SYMBOLSUFFIX` and LAPACK 3.12 both give `dgemm_64_`, MKL has `dgemm_64` too, and Accelerate
`dgemm$NEWLAPACK$ILP64`), so it is a provider fact of its own (Fortran Symbol mangling) whose
default is `dgemm_64_`. BLASius looks these names up for its Fortran entry points (§4.4) and for
the CBLAS and LAPACKE Adapters, which serve the C surface from a provider's Fortran routines.

## 6. Runtime components

### 6.1 `DispatchTable` (src/mgr/dispatch_table.*)

- One `detail::SymbolTable` per provider and index width: the `DLMgr` handle, the
  `ProviderConfig`, the detected thread control, and one atomic entry per dispatched
  routine (2625 for the C names and 2089 for the Fortran ones, about 38 KB), filled lazily by CAS
  and never changed once filled. Tables are retained for the table's lifetime, so a Swap back is free and
  an in-flight call never reads freed memory.
- Two Slots, dense LP64 and dense ILP64, each one atomic pointer to the Active
  provider's table, plus a mutex that serialises Swaps on that width and a Swap
  counter. Nothing on the hot path takes a lock.
- **Swap** (`swap(cfg)`, alias `loadProvider`) runs the prepare steps on the incoming
  table, then publishes it with one atomic exchange. The steps are a named, ordered
  list: `refuse_conflicts` → `preload_runtime` → `open` → `prime` → `rebind` → `init` →
  `lapacke_source` → `check_responds` → `detect_thread_control` → `gap_fallback` →
  `refuse_runtime` → `apply_thread_count` → `apply_nancheck`. Only the last two run on
  every Swap; the others are skipped when swapping back to a retained provider.
  `insertPrepareStep(after, step)` adds a step by name. Any failing step leaves the
  Active provider as it was.
- After the steps succeed and before the publish, every Swap (first-use resolution
  included) runs the read-only **Consumer scan** (`consumer_scan.*`): for each loaded
  object that depends on `libblasius` or `libblasius_override`, it reads where the
  dynamic relocations against standard CBLAS/LAPACKE names point, and reports those
  bound outside BLASius (a Bypass). It writes nothing, never fails the Swap, and is
  skipped when no object has been loaded or unloaded since the last scan
  (`dlpi_adds`/`dlpi_subs`; on macOS dyld's add-image and remove-image callbacks).
  A Bypass at the Slot's width turns the Swap's `Ok` into `SwappedWithBypass`; the
  Swap still publishes. `blasius_scan_bypasses` runs the same scan on request over
  every loaded object, for programs served through a drop-in library.
- `slotInfo(width)` reports the Active provider's name, library path, Symbol
  mangling, Binding mode, thread-control kind, the Swap counter and the Bypasses
  found at the last publish; the C ABI reports them through
  `blasius_get_slot_info` and `blasius_get_bypasses` (`blasius_runtime.h`), beside
  the lookups, coverage and `blasius_load_all`.
- `instance()` is heap-allocated and never destroyed, and its Slots are a
  constant-initialised global (`detail::g_active_tables`), so stubs called during
  static destruction stay safe. Independent tables can be constructed freely (the
  tests do); stubs always use `instance()`.
- Lifecycle: each Slot resolves on the first dispatched call at its width. `reset()`, a
  test hook, unpublishes both Slots, forgets the requested thread count and keeps the
  retained tables.

### 6.2 `DLMgr` (src/mgr/dynamic_loader.*)

Thin OS-abstraction over `dlopen`/`dlsym`/`dlclose` vs
`LoadLibraryEx`/`GetProcAddress`/`FreeLibrary` via the inline functions of
`blasius::detail::dl` in [dl.hpp](../src/mgr/dl.hpp). Notable behaviours:

- `loadFunc` guards against a null handle: on glibc, `dlsym(nullptr, …)` is
  `RTLD_DEFAULT` (global-scope lookup), so without the guard an unloaded manager could
  silently resolve symbols from the wrong place.
- `closeLibrary()` returns one success convention, a `bool`: `dl::close` normalises
  `dlclose` (0 on success) and `FreeLibrary` (non-zero on success).
- Everything is opened `RTLD_LOCAL`, so provider symbols do not leak into the global
  namespace and capture BLASius references or each other (§3.1), and `RTLD_NODELETE`. On
  ELF and Mach-O a dense provider is opened by `openProvider`
  ([provider_isolation.cpp](../src/mgr/provider_isolation.cpp)) with `RTLD_NOW`, and the
  `DLMgr` adopts the handle. `DLMgr::loadLibrary` itself, which the sparse providers and
  pin libraries use, opens with `RTLD_LAZY`.
- The one exception is an OpenMP runtime that a provider needs loaded before it
  (the `preload_runtime` step), which is opened `RTLD_GLOBAL`.

### 6.3 Configuration (src/config/, presets/)

Provider facts are data: [presets/providers.toml](../presets/providers.toml) is the
source, `tools/gen_presets.py` generates `presets/generated/provider_presets.hpp`
and `cells.json` from it, and nothing about a provider is hand-written in C++.

The **resolver** ([resolver.hpp](../src/config/resolver.hpp)) merges every source
into one configuration per Slot (a Surface at one index width) plus the process-wide
fields, with provenance, highest source first (ADR 0004): Application override,
environment (`BLASIUS_*`), config file (`blasius.toml`: the one named in code, else by `BLASIUS_CONFIG`, else in
the build's `BLASIUS_CONFIG_DIR` or next to the installed library), Consumer default, Default search. A Slot's
`provider` and `baseline` fields are provider specs (a word, a path or `lib=`, plus
mangling), taken whole from the highest source that states any of them; a word is
filled from the generated presets for the Slot's width. The resolver loads
nothing: the Slot's owner resolves its Slot at first use and again on a Swap, then
acts on the answer.

`providers::candidatesFor()` ([registry.hpp](../src/providers/registry.hpp)) turns a
resolved identity into `ProviderConfig` candidates, tried in order:
`ProviderConfig { lib_path, prefix, suffix, index_width, threading, ... }` is one
library to open and how its symbols are named, and is what a Swap prepares. The
dense Slots resolve `provider` and `baseline` (Gap fallback, ADR 0008); the sparse
Slots resolve `provider` and `baseline` (the Active provider and the provider that
serves a matrix it declines, or an operation it lacks).

`threading` is a descriptive hint only; actual thread control is
runtime-detected (§6.5).

### 6.4 Errors and logging (src/utils/)

- [errors.hpp](../src/utils/errors.hpp): the `Status` enum, `to_string` and `ok()`: `Ok`,
  the reasons a load or Swap can fail (`LibraryNotFound`, `SymbolNotFound`, `NoProvider`,
  `InvalidConfig`, `Unsupported`, `ProviderFailure`, `IsolationFailed`), the refusals
  (`RefusedSameNamesBothWidths`, `RefusedOpenMpFamily`), `SwappedWithBypass` for a Swap that
  published but does not reach every Consumer, and `Unserved`.
- [logging.hpp](../src/utils/logging.hpp): level-gated logger, to stderr unless the
  Consumer sets a sink. The level comes from `BLASIUS_LOG`
  (`off|error|warning|info|debug`, default `warning`) until the resolved `log` field sets it.
  Candidate-probe misses log at `info`, per-symbol misses at `debug`, unusable
  configuration at `warning`/`error`.

- [blasius_expected.hpp](../include/blasius/blasius_expected.hpp) (included
  internally as [expected.hpp](../src/utils/expected.hpp)): `blasius::expected<T, E>`,
  `unexpected`, `unexpect`. One implementation serves the library and the
  header-only C++ wrapper ([blasius.hpp](../include/blasius/blasius.hpp)), so it
  is an installed C++20 header; the C headers never include it. **The rule:** inside BLASius, a function that can fail
  returns an expected-style result (a `T`, or an `E` saying why not) instead of a
  status plus out-parameters, wherever the language allows. The C ABI keeps
  `blasius_status`, because C can't carry a C++ type: the C layer (`src/capi/`)
  turns `.error()` into a `blasius_status` with `toC` at the boundary, and the C++
  wrapper turns it back into `blasius::expected<T, blasius::status>` on the
  Consumer's side. A function that fills a caller's fixed
  buffer and reports `needed` for a retry may keep that shape (the C buffer
  contract reports `needed` alongside the error).
  **How the type is chosen:** at compile time only. When the standard library has
  `std::expected` with the monadic operations (`__cpp_lib_expected >= 202211L`,
  C++23), the names are the `std` ones and `BLASIUS_HAS_STD_EXPECTED` is 1;
  otherwise the header defines a minimal type of its own (written from the
  C++23 specification, no exceptions: `value()` on an error stops the process)
  and the macro is 0. Each choice sits in its own inline namespace
  (`blasius::std_expected`, `blasius::own_expected`), so translation units that
  choose differently can't collide. The C++ wrapper declares every one of its names
  in that same inline namespace, because its functions return `expected` and a
  return type is not part of a function's mangled name: without it, a C++20 and a
  C++23 translation unit would each define `blasius::get_slot_info(slot)` with a
  different `expected` layout, and the linker would keep one. CMake builds BLASius as C++23 when the
  compiler supports it, else C++20 (the floor); `-DBLASIUS_CXX_STANDARD=20|23`
  forces one, and configure prints the standard and which `expected` it gives.

The dispatch path itself stays exception-free and allocation-light; the only fatal
path is the abort described in §3.5.

### 6.5 Thread control (src/mgr/blasius_threads.cpp, thread_control.{hpp,cpp}, DispatchTable)

One thread-control endpoint serves every provider: one **requested count** N, delivered on
every thread that calls through BLASius (ADR 0005).

The family of a provider is the preset's `thread_control` fact; prepare reads only what
a preset cannot state, once per provider. A provider loaded by path without a preset
keeps a symbol probe (OpenBLAS family, then MKL, then OpenMP).

| Family | On set and at each publish | On each calling thread |
|--------|----------------------------|------------------------|
| OpenBLAS pthreads (`openblas_get_parallel` = 1) | `openblas_set_num_threads(N)`, provider-mangled | none |
| MKL INTEL, GNU layers | `MKL_Set_Num_Threads(N)` | none |
| MKL TBB, MKL sequential, `serial` baseline, `none` | none | none |
| OpenMP-served (OpenBLAS OpenMP, ArmPL `_mp`, `openmp` baseline) | none | `omp_set_num_threads(N)` on the **serving runtime** |
| AOCL | `bli_thread_set_num_threads(N)` | `bli_thread_set_num_threads_local(N)`, then `fla_thread_get_num_threads()` and `fla_thread_set_num_threads(N)` |
| Accelerate | none | `BLASSetThreading(N == 1 ? SINGLE : MULTI)` |

The **per-thread re-apply hook**: a process-wide generation (`g_thread_generation`) is
bumped on every set, every Swap publish (after the table store), when a Baseline
provider opens, and in a `fork()` child (`pthread_atfork`). Each stub call
(`stubTarget`) loads it before the table and compares it with a thread-local copy for
the Slot; a mismatch calls `syncThreadCount`, which runs the per-thread setters of the
Active provider and of its open Baseline provider, then records the generation.
Default TLS model, no fast-path flag. Calls through a looked-up or pinned pointer skip
it (ADR 0005); set-and-leave, no save and restore.

The **serving runtime** is found at prepare by binding the provider's own `GOMP_parallel`
or `__kmpc_fork_call` global-first, `dladdr`, and `dlopen(RTLD_NOLOAD)` on the object
that defines it; `omp_set_num_threads` / `omp_get_max_threads` come from that object.

With no count requested no setter is called. `threads = 0` is the physical cores in the
process's CPU affinity mask (`physicalCoresInAffinity`), worked out when applied.

API shape:

- `DispatchTable::setNumThreads(n)` records the resolved count, bumps the generation and
  applies the process-wide setters; `getNumThreads()` returns the requested count (0
  when none) without touching a provider; `setNumThreads(n, width)` and
  `providerNumThreads(width)` are per-Slot, for tests and diagnostics.
- `blasius_set_num_threads(int)` / `blasius_get_num_threads(void)` on the process-wide
  instance. `get` never loads a provider. One count covers dense LP64, dense ILP64 and
  sparse (`SparseSlots::applyNumThreads`).
- `blasius_get_slot_info`: `thread_control`, `control_kind` (`count`, `on_off`, `none`) and
  `serving_runtime`.

## 7. Platform notes

| Concern | Linux and macOS | Windows (MSVC) |
|---------|-----------|----------------|
| Exported stubs | strong, `blasius_*`, linker export list (`blasius.map` / `blasius.exp`) | strong, `__declspec(dllexport)`; no asm labels, so the header uses the macro path |
| Preload source | `LD_PRELOAD` / `DYLD_INSERT_LIBRARIES`, as a configured `preload` source (§3.4) | no equivalent; use `BLASIUS_DENSE_PROVIDER` |
| Loader | `dlopen`/`dlsym` | `LoadLibraryEx`/`GetProcAddress` |
| Loader diagnostics | `dlerror()` | `GetLastError` text through `FormatMessageA` |

BLASius is built and tested on Linux x86_64, and on macOS 15 on an Intel Mac
([what differs there](ADOPTING.md#10-macos)). On Linux aarch64 it has run under emulation (qemu)
only, and on Apple Silicon not at all. The Windows code paths have never been built or tested.

## 8. Deliberate limitations

- **GPU providers** (cuBLAS, ROCm): not implemented. They cannot use the CBLAS dispatch
  path; [GPU_SPARSE.md](GPU_SPARSE.md) has the design and what it needs first.
- **Sparse Adapters beyond oneMKL and AOCL-Sparse**: not implemented.
  [SPARSE.md](SPARSE.md) describes the surface and the
  [sparse internals](internals/sparse.md) the parts a new Adapter plugs into.
- **Negative increments and transpose in the fixture**: the *test fixture* implements
  only what tests exercise; real providers are unaffected.
- **`cblas_xerbla`**: not exported (varargs); providers' own xerbla applies.

## 9. Installation and consumption

`cmake --install` ships:

- `libblasius.so.0.N.P` with the `libblasius.so.0.N` (SONAME) and `libblasius.so`
  symlinks (on macOS `libblasius.0.N.P.dylib`, `libblasius.0.N.dylib` and `libblasius.dylib`), and the
  `blasius` command;
- the standard-name libraries of §3.2 (`compat`, `compat64`, `fortran`, `fortran64`, `override`), and on
  Linux the drop-in libraries with a distribution's names, in `<libdir>/blasius/dropin/`;
- the headers under `include/blasius/`: the C API and generated tables, the header-only
  C++20 wrapper (`blasius.hpp`, `blasius_expected.hpp`) and the C++ definitions of the C API
  (`abi/`), and the source of the Fortran modules. The library's own C++ headers under `src/` are not installed;
- a CMake package (`BLASiusConfig.cmake`, version-compatible per `SameMinorVersion`, target
  `BLASius::blasius`) and pkg-config files;
- the Shipped baseline, in the form [BUILDING.md](BUILDING.md#how-the-shipped-baseline-is-delivered) describes.

Install components are `BLASius_Runtime` and `BLASius_Development`. CMake Consumers:

```cmake
find_package(BLASius 0.2 REQUIRED)
target_link_libraries(app PRIVATE BLASius::blasius)
```

All exported include paths use `$<BUILD_INTERFACE>`/`$<INSTALL_INTERFACE>`
generator expressions, so `add_subdirectory` embedding keeps working.

## 10. Design rationale index

| Decision | Rationale |
|----------|-----------|
| C interface first | Best cross-platform/language compatibility; avoids Fortran ABI variance |
| Fortran names are entry points on the dense Surface | One Swap moves C and Fortran callers together (ADR 0014) |
| Fortran entry points are typed functions made from one generated list, with no assembly | BLASius compiles on any processor (ADR 0020) |
| The NumPy and SciPy wheels are served by libraries opened in the process, on request | No other route reaches them without editing their files or the environment of every child process (ADR 0017) |
| Prefixed exports, standard names in separate libraries | Standard names exported by `libblasius` can be captured by a preload or global-scope provider, and capture providers in turn (ADR 0002); the opt-in compat and override libraries keep zero-cost replacement possible |
| Conventions as preset data | New provider = new preset row, no mangler code change |
| Large generated files are made by the build, not committed | One source for each of them; no repository growth or unreadable diffs. The cost is Python to build from source, not to use an install |
| Enums stay `int` in ILP64 | Matches every known provider ABI; only index integers widen |
| `size_t` for `CBLAS_INDEX` | Matches OpenBLAS/scipy-openblas; noted as a portability watch-point for exotic providers |
| Abort when a call cannot be served and cannot report it | CBLAS has no error channel; silent failure is worse. A LAPACKE routine that returns `info` reports instead (§3.5) |
| LP64 `i?amax` truncates to 32 bits | Correct for every provider (an LP64 `N` is at most `INT_MAX`), so no per-provider property or branch |
| `RTLD_LOCAL` provider loading | Keeps provider symbols out of the global scope so they cannot capture BLASius references or each other |
