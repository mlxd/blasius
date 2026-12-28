# Providers

A provider is the BLAS library that does the work behind BLASius. This page is for anyone who
picks one or adds one: which providers BLASius knows by name, how it finds them, what it does when
none is named, and what to watch for with each. To set a provider, start with
[CONFIGURATION.md](CONFIGURATION.md); this page has the details behind it.

## The providers BLASius knows

Name one with its word, for example `BLASIUS_DENSE_PROVIDER=mkl`. That sets one index width, LP64 by
default; `BLASIUS_DENSE_ALL_PROVIDER=mkl` sets both ([CONFIGURATION.md](CONFIGURATION.md#environment-variables)).

| Word | Library | Platforms | Both index widths in one process | Needs |
|------|---------|-----------|----------------------------------|-------|
| `shipped-baseline` | the OpenBLAS built with BLASius, the default | all | yes | nothing |
| `openblas` | the system's OpenBLAS | all | on Linux, if the ILP64 library's names end in `64_`; macOS has LP64 only | `libgfortran` from GCC 13 or newer |
| `scipy-openblas` | the `scipy-openblas32` and `scipy-openblas64` wheels | Linux aarch64; elsewhere it loads, but isn't supported ([§4.1](#41-licence-facts)) | yes | `import blasius` in Python; elsewhere, its path |
| `netlib` | the reference BLAS and LAPACK | Linux | if the ILP64 library's names end in `_64` | `libgfortran` from GCC 13 or newer |
| `mkl` | Intel oneMKL | Linux x86_64 | yes | 2022.2.0 or newer for ILP64; for Python, [`pip install "blasius[mkl]"`](API_PYTHON.md#onemkl-from-pip) brings one |
| `aocl` | AMD AOCL | Linux x86_64 | no | |
| `armpl` | Arm Performance Libraries | Linux aarch64, macOS on Apple Silicon | no | an OpenMP runtime, unless `threading=serial` |
| `accelerate` | Apple Accelerate | macOS 15 or later | yes | |

Any other library works by its path, with its Symbol mangling stated in the same text:
`BLASIUS_DENSE_LP64_PROVIDER=/opt/lib/libfoo.so,prefix=foo_`. A library with no CBLAS or LAPACKE of
its own is served through an Adapter ([§1.4](#14-providers-with-fortran-routines-only)).

The sparse Surface has its own words: `mkl` (oneMKL 2024.1 or newer) and `aocl` on Linux x86_64, and
`reference` everywhere ([SPARSE.md](SPARSE.md)).

[§5](#5-provider-specific-notes) has notes on each provider, [§2](#2-default-search) says what runs
when you name none, and [§3](#3-adding-a-provider) is for adding one.

## 1. Where provider facts live

**The facts are data, not code.** [presets/providers.toml](../presets/providers.toml)
is the hand-edited source: for each provider word and platform it records whether
the provider is supported, its artifacts per index width (file names, shared or
static), the Symbol mangling of each artifact, the thread-control kind, the OpenMP
runtime family, the isolation hooks (`prime`, `init`), the layer files a provider
loads itself (`layers`, [§1.3](#13-what-blasius-rebinds-for-a-provider-linux)) and
version floors.
`tools/gen_presets.py` turns it into the committed outputs under
[presets/generated/](../presets/generated/): `provider_presets.hpp` (the C++ tables
the library compiles in) and `cells.json` (the supported cells of the
provider x platform x width matrix). `tools/ci/check_codegen.py` checks both are
current and deterministic. There are no hand-written presets in C++.

The resolver ([src/config/resolver.hpp](../src/config/resolver.hpp)) fills a
provider word from those tables for the Slot's width, and
`providers::candidatesFor()` ([registry.hpp](../src/providers/registry.hpp)) turns the
resolved identity into the load candidates a Swap tries in order. A candidate is a
`ProviderConfig`: one library to open at one width and how its symbols are named.
It is what a Swap prepares; it is not configuration.

**Symbol names.** The mangler builds `prefix + base_name + suffix` for C-interface symbols from the
artifact's mangling, so LAPACKE symbols follow the same convention as CBLAS
(`LAPACKE_dgesv` becomes `scipy_LAPACKE_dgesv64_` under scipy-openblas, ILP64).
Illustrative rows (the file is authoritative):

| Provider word | Width | Mangling | `cblas_dgemm` becomes |
|---------------|-------|----------|----------------------|
| `shipped-baseline` | LP64 | prefix `blasius_lp64_` | `blasius_lp64_cblas_dgemm` |
| `shipped-baseline` | ILP64 | prefix `blasius_ilp64_` | `blasius_ilp64_cblas_dgemm` |
| `openblas` | LP64 | none | `cblas_dgemm` |
| `openblas` | ILP64 | suffix `64_` (Fedora), else none (Arch, Debian) | `cblas_dgemm64_`, else `cblas_dgemm` |
| `scipy-openblas` | LP64 | prefix `scipy_` | `scipy_cblas_dgemm` |
| `scipy-openblas` | ILP64 | prefix `scipy_`, suffix `64_` | `scipy_cblas_dgemm64_` |
| `netlib` | LP64 | none | `cblas_dgemm` |
| `netlib` | ILP64 | suffix `_64` | `cblas_dgemm_64` |
| `mkl` | LP64 | none | `cblas_dgemm` |
| `mkl` | ILP64 | suffix `_64` | `cblas_dgemm_64` |

One `libmkl_rt` serves both widths under distinct names: the plain ones take 32-bit integers
and the `_64` ones 64-bit integers. BLASius does not use MKL's interface layer to pick a
width, because that layer is process-wide (ADR 0007). `aocl`, `armpl` and `accelerate` have
their own rows in the file.

Fortran-symbol conventions differ per provider in *where* the suffix lands relative to
the trailing underscore (OpenBLAS: `dgemm_64_`; LAPACK 3.12: also `dgemm_64_`, but
derived differently; MKL: both `dgemm_64` and `dgemm_64_`; Accelerate: `dgemm$NEWLAPACK`, with no underscore).
Calls by a C name look up C-interface names. The Fortran entry points and the Adapters look up Fortran names, under the
provider's own Fortran Symbol mangling: the preset's, or the OpenBLAS placement derived from
`prefix=` and `suffix=` for a provider with no preset.

### 1.1 Configuration sources

Which provider a Slot uses is resolved from these sources, highest first
([ADR 0004](adr/0004-two-programmatic-configuration-tiers.md)):

1. Application override (code);
2. environment (`BLASIUS_DENSE_PROVIDER`, `BLASIUS_DENSE_LP64_PROVIDER`,
   `BLASIUS_SPARSE_ILP64_PROVIDER`, ... and the same with `_BASELINE`);
3. the config file (`blasius.toml`, next to the installed library unless you name another
   place: [CONFIGURATION.md](CONFIGURATION.md#where-the-configuration-file-is); keys such as
   `dense.lp64.provider` and `sparse.lp64.baseline`);
4. Consumer default (code);
5. the Default search.

A Slot is one Surface (dense or sparse) at one index width. Its `provider` and
`baseline` fields each take a provider spec: a word from the facts file, a path, or
`lib=` (Linux only), with optional mangling. Provider identity is taken whole from the highest
source that states any of it. Every resolved field reports its source, and
`BLASIUS_LOG=info` logs the choices made.

### 1.2 Finding a provider word's library

A provider word finds its library on the machine from one data entry, the
`discovery` list of its facts row
([ADR 0007](adr/0007-default-search-is-baseline-first-with-auto-opt-in.md)). The
first match wins:

1. an explicit path (`path=`, or `lib=` on Linux) in the spec, which names no word;
2. the vendor environment variable (`MKLROOT`, `ARMPL_LIBRARIES`, `ARMPL_DIR`,
   `AOCL_ROOT`), read like every `BLASIUS_*` variable, so a setuid or setgid process
   ignores it;
3. for `scipy-openblas` and `mkl`, the library that pip installed, once `import blasius` has said
   where it is;
4. the standard install locations, where a glob that finds several versions takes
   the highest (`libmkl_rt.so*`, `/opt/arm/armpl_*/lib`; AOCL's gcc build before aocc), and on macOS
   Homebrew's `openblas`;
5. the bare loader name.

So for `mkl`, `MKLROOT` comes first, then the oneMKL in your Python environment, then the one in
`/opt/intel/oneapi`. Being found is not being chosen: whatever is installed, you still name it, or
ask for the best one with `auto`.

The sparse word `mkl` finds its library the same way, so both Surfaces open one oneMKL. The
sparse word `aocl` looks for `libaoclsparse.so` beside the library the dense word finds for the
same width, then asks the loader for it.

A path or name that leads back to BLASius itself (`libblasius`, `libblasius_override`, a
drop-in library, or a library that needs one or passes their functions on) is refused with status
`unsupported`, because BLASius would only call itself. A drop-in library may be called `libblas.so.3`
([DROP_IN_SYSTEM.md](DROP_IN_SYSTEM.md)): it is known by a mark it exports, not by its name.

`armpl` loads `_mp` and `aocl` its `MT` tree by default; `threading=serial` selects
the serial file. ArmPL's `_mp` file has no `DT_NEEDED` on its OpenMP runtime, so it
loads only where a runtime is already in the process. Before opening it, BLASius
preloads, with `RTLD_GLOBAL`, the runtime the preset's `openmp_family` names: `libgomp`
for the Linux GCC build, found in the install's own `lib` directory if it ships one,
else through the loader; with `omp=llvm` (an LLVM-built ArmPL, unmeasured) `libomp`; on
macOS the bundled `libomp.dylib`, by absolute path. It never preloads a different
runtime to unify with another one, and it does nothing when the runtime's entry
(`GOMP_parallel` or `__kmpc_fork_call`) is already in global scope or under
`threading=serial`. A `libomp` preload is held to the one-LLVM-runtime rule
(the Serving runtime entry in the glossary): where a different `libomp` or `libiomp5`
serves a provider or has started, the preload is refused before anything is mapped
(`refused_openmp_family`), and `auto` skips `armpl`. Where no runtime can be preloaded,
or `_mp` will not open (macOS), `armpl` serves its serial file with a Warning; on Linux
the Swap fails instead. The risks are accepted (ADR 0007): another runtime in the
process, and oversubscription in a Consumer that already uses OpenMP. `accelerate` is the framework path, probed with `dlopen`.
`scipy-openblas` is found only in the lib dir the Python package hands in; elsewhere
it takes an explicit path. A program without Python finds a pip-installed oneMKL through
`MKLROOT=<environment>`. With `BLASIUS_LOG=info` the Swap logs the path and the
kind of location that matched, and introspection shows the path. A word that finds
nothing, or whose library fails to load, logs a Warning naming where it looked and
the Slot uses the Baseline provider (`on_missing=abort` makes that fatal; for a sparse Slot,
`sparse.on_missing` can choose separately, [SPARSE.md](SPARSE.md#missing-operations-and-providers)).

The resolver is library code over the parsers and the generated tables; it loads
nothing. The Slot's owner (the dense `DispatchTable` or the sparse `SparseSlots`)
resolves its Slot once, at first use, and again on a Swap.

### 1.3 What BLASius rebinds for a provider (Linux)

A provider opened with `RTLD_LOCAL` still resolves its own calls against global scope
first, so another library that defines the same names can capture them. When BLASius
first prepares a provider, it **rebinds**: it rewrites the provider's references so
they reach the provider's own definitions
([ADR 0001](adr/0001-targeted-rebinding-for-provider-isolation.md)). It rewrites only
the provider's **owned set**, the libraries it can prove are the provider's:

- the provider's own file and the libraries it links (its `DT_NEEDED` closure);
- the extra libraries ("layers") the provider loads itself, at run time, during the
  prime hook. MKL's `libmkl_rt` is the example: one small call makes it load its
  core, threading, interface and CPU-specific layers. They are found one of two ways:
  - **the preset names them.** The `layers` field of the provider's preset
    ([providers.toml](../presets/providers.toml)) lists their file names (MKL:
    `libmkl_core.so*`, `libmkl_intel_thread.so*`, `libmkl_intel_lp64.so*`, ...). A
    loaded library with one of those names (its soname, or its file name when it has
    none) is owned.
  - **no preset names them** (a provider loaded by path, or a preset with no
    `layers`): a library loaded since BLASius started opening the provider whose file
    sits in the provider's own directory is owned.

The C library, `libm`, `libgcc_s`, `libstdc++` and the OpenMP runtimes are never in
the owned set, so `malloc`, the unwinder and OpenMP keep resolving normally. A runtime
load owns only what it brought in; a library that was loaded before is shared with
the rest of the process and is left alone.

**Libraries other threads load or unload at the same time are never touched.** A
Python import, a plugin host or any other thread may `dlopen` and `dlclose` its own
libraries while a Swap prepares a provider. BLASius does not rebind them, and it never
reads a library it does not hold open: each owned library is pinned (opened
`RTLD_NOLOAD`) while it is read and rewritten, and stays loaded as long as the
provider (which BLASius opens `RTLD_NODELETE`) does.

**The accepted limit.** A provider with no preset that loads extra layers at run time
from **outside** its own directory has those layers left un-rebound, so their calls
can still be captured by another library that defines the same names. Without a
preset, BLASius cannot tell such a layer from a library another thread loaded at the
same moment. (In the other direction, a library another thread loads from the
provider's own directory during that first prepare, with no preset naming the
layers, is treated as the provider's.) **The remedy** is a preset whose `layers` list
names the provider's layer files: then exactly the named libraries are owned, wherever
they live. See [§3](#3-adding-a-provider) for adding a provider.

### 1.4 Providers with Fortran routines only

Two Adapters, both compiled into `libblasius`, serve the C interfaces from a provider's Fortran
routines: the CBLAS Adapter and the LAPACKE Adapter.

**Fortran BLAS only.** A library loaded by `path=` or `lib=` that has Fortran
BLAS (`dgemm_`) and no `cblas_*` serves the CBLAS Surface through the CBLAS Adapter with no
flag (`cblas = auto`, which is what an unstated field means for such a provider; `adapter`
forces it, `native` turns it off and sends every CBLAS routine to the Baseline provider). Give it
its Fortran Symbol mangling (`fortran_prefix=`, `fortran_suffix=`, derived from `prefix=` and
`suffix=` when left out) and, if it was not built by gfortran or Flang, its
`fortran_returns`: the Adapter reads the REAL and COMPLEX results of `?dot`, `?nrm2`, `?asum` and
the like that way. A library that has Fortran LAPACK only serves no CBLAS, and Swap logs one Warning
for it. Every preset is `cblas = native`: a provider BLASius knows by name already ships
its CBLAS. [CONFIGURATION.md](CONFIGURATION.md) has the settings, and ADR 0012 the reasons.

**Lookups of Adapter routes.** A provider whose LAPACKE or CBLAS is served through an
Adapter (`lapacke` or `cblas` is `auto | adapter` over its Fortran routines, as for
`accelerate`'s LAPACKE) can
still be looked up, by spec or by name. The lookup returns a pinned Adapter entry from a
pool of `BLASIUS_ADAPTER_PIN_SLOTS` slots per index width, compiled into `libblasius` in every
build (CMake option, default 2, at most 64, about 1.3 MB of code per slot; 0 builds none). Each provider identity takes one slot, holding the pinned entries of both Surfaces: its
resolved library path, Fortran Symbol mangling, Fortran return convention (`fortran_returns`)
and width, so `lapacke = auto` and `lapacke = adapter` on one library share a slot, as do its
LAPACKE and CBLAS lookups, while
`fortran_returns = gnu` and `fortran_returns = f2c` on one library take one each. A process that looks up Adapter routes on more providers than that,
at one width, gets `BLASIUS_STATUS_UNSUPPORTED` for the extra ones and one Warning
([Lookups from C](API_C.md#lookups-from-c); ADR 0005). The `adapter_pin_libs` field adds slots at run
time (`BLASIUS_ADAPTER_PIN_LIBS`, `blasius.toml`, or the typed setters): shared pin libraries,
opened when a lookup first needs a slot and accepted only when built from this exact BLASius
(the same version and the same hash of the generated CBLAS and LAPACKE tables). They count against
the same cap of 64 slots per width. A static `libblasius.a` ignores the field.

**Baseline providers with Fortran LAPACK only.** A Baseline provider takes the same `lapacke`
field. `baseline = accelerate` has the preset `auto`, and no LAPACKE of its own, so a
LAPACKE Gap on the Active provider is served by the Adapter over Accelerate's Fortran LAPACK,
through a pinned entry that takes a slot from the pool above. A netlib `liblapack` named as
the baseline without `liblapacke` has the preset `native`, so it serves no LAPACKE Gap and
logs one Warning when it opens; state `lapacke = auto` or `adapter` on it to use the Adapter
([FAILURES.md](FAILURES.md), ADR 0008).

**Baseline providers with Fortran BLAS only.** The `cblas` field does the same for CBLAS Gaps.
A netlib `libblas` named as the baseline without `libcblas` has the preset `cblas = native`, so
it serves no CBLAS Gap and logs one Warning when it opens; state `cblas = auto` or `adapter` on
it, and a CBLAS Gap on the Active provider runs on its Fortran BLAS through a pinned Adapter
entry (route `baseline_adapter`). The entry shares the baseline's slot with its LAPACKE entries
and takes one from the pool above: with none free, or `BLASIUS_ADAPTER_PIN_SLOTS=0`, the Gap is
Unserved and a CBLAS call, which has no `info` return, logs and aborts. A Fortran-BLAS-only
baseline needs at least one free slot per width ([FAILURES.md](FAILURES.md),
ADR 0008, ADR 0012).

### 1.5 Fortran return convention

`fortran_returns = gnu | intel | f2c` says how a
provider's Fortran-style functions return their result (ADR 0012); both Adapters read
results that way (`?lange` and `?lamch` for LAPACKE, `?dot` and `?nrm2` for CBLAS). In
`presets/providers.toml` `mkl` and `accelerate` state `intel`, which is how `libmkl_rt` returns
COMPLEX in its default interface layer and how Accelerate's `$NEWLAPACK` routines return it, and
every other preset states `gnu` (gfortran and Flang builds). An
AOCL built with AOCC also needs `intel`; the `aocl` preset describes the GCC build. A provider
you load by path needs `intel` when it was built by Intel's Fortran
compilers in their default mode, and `f2c` when it was built by f2c, g77 or gfortran
`-ff2c` (CLAPACK and other old reference builds), for example
`BLASIUS_DENSE_LP64_PROVIDER=/opt/lib/liblapack_f2c.so,fortran_returns=f2c`. BLASius never
probes it: a wrong value reads garbage from REAL functions and shifts the arguments of COMPLEX ones. See
[CONFIGURATION.md](CONFIGURATION.md) for the setting.

## 2. Default search

When a width slot is empty and no `provider` is configured for it, Default
search runs ([src/providers/registry.cpp](../src/providers/registry.cpp),
ADR 0007). It is exactly **Baseline provider → Shipped baseline**, on every
platform and for both widths. Unless `baseline` names another provider (§2.1), both are the
Shipped baseline:

| Width | Library | Mangling |
|-------|---------|----------|
| LP64 | `<directory of libblasius>/blasius/libblasius_openblas_lp64` | `blasius_lp64_` prefix |
| ILP64 | `<directory of libblasius>/blasius/libblasius_openblas_ilp64` | `blasius_ilp64_` prefix |

The directory is found with `dladdr` on libblasius itself (the spelling it was
loaded under, then with symlinks resolved), so a moved install tree still finds
it. A static libblasius has no file to start from and uses the
`BLASIUS_BASELINE_DIR` it was configured with. The build tree has the same
layout: `blasius_stage_baseline()` (ext/baseline) links the baseline files into
`<target dir>/blasius/` after each build of libblasius and of the test
executables that need them.

With `BLASIUS_BASELINE_LINK=embedded` (the default for a static libblasius)
there are no baseline files: both widths are linked into libblasius and
registered there as the `shipped-baseline` provider under static link (ADR 0003,
[BUILDING.md](BUILDING.md#how-the-shipped-baseline-is-delivered)). Default search and Gaps use that registration, with the same
`blasius_lp64_` and `blasius_ilp64_` prefixes; its library path is the module
that holds libblasius.

There is no system probing. A system OpenBLAS, scipy-openblas, netlib or MKL is
never picked up unless it is named, through the environment, configuration or the
programmatic API. A named provider that cannot be used logs a warning and falls
back to the Baseline provider (`on_missing=abort` makes it a failure; `sparse.on_missing`
overrides that for sparse).

A `BLASIUS_BASELINE_LINK=none` build, or a width left out of
`BLASIUS_BASELINE_WIDTHS`, has no Shipped baseline for that width. With nothing
named, the first call logs an error naming the configuration options
(`BLASIUS_DENSE_PROVIDER`, the config file, or the programmatic API) and aborts.

### 2.1 The `baseline` field

`baseline = <provider>` names the Baseline provider of a Slot. It is the one library
that serves a Gap on the dense Surface. On the sparse Surface it serves a matrix the Active
provider declines, and an operation the matrix's provider lacks. A Baseline provider that cannot be loaded
logs a Warning and the floor under it serves instead:

| Surface | Baseline provider when `baseline` is not set | Floor under a configured one that fails |
|---------|-----------------------------------------------|------------------------------------------|
| dense | the Shipped baseline | the Shipped baseline |
| sparse | the built-in reference provider (plain loops, no library) | the built-in reference provider |

On the sparse Surface `sparse.<width>.baseline` takes the same specs as
`sparse.<width>.provider`: a registered Adapter name (`mkl`, `aocl` or `reference`), or a
path or `lib=` offered to each registered Adapter in order. It is prepared the first
time a matrix needs it and then frozen with the Slot, independently of the Active
provider. A matrix the Baseline provider also declines ends on the reference
provider, which takes every matrix. `auto` is not a Baseline provider.

### 2.2 Best-available search (`auto`)

`provider = auto` opts a dense Slot in to the **Best-available search**
([ADR 0007](adr/0007-default-search-is-baseline-first-with-auto-opt-in.md)). Each
width resolves on its own: BLASius tries each word of the Slot's effective
`auto_order` in turn, through the same discovery (§1.2) and Swap prepare as a named
word. A word that finds nothing, fails to load, does not respond under its mangling,
is refused at prepare (a second LLVM-family OpenMP runtime, the same names in both widths), or was
loaded elsewhere with exports that collide with global scope is skipped, with an
Info. The first word that publishes wins; the winner is logged at Info and shown by
the Slot's introspection. The list ends at the Baseline provider, so mixed results
are normal (LP64 on `mkl`, ILP64 on the Shipped baseline).

Keys written on `auto` apply to every word it tries: `threading=`,
`omp=`, `binding=`, `lapacke=` and `cblas=`. `provider = auto,threading=serial` is the best
available provider, serial. A word that cannot honour a key (no serial variant
installed, no registration under `binding=static_link`, ...) is skipped like any other
unavailable word, with an Info saying why. Provenance and `explain` show the keys as
written on `auto`. A path or `lib=` on `auto` is rejected, as a second identity. The
name-decoration keys `prefix=`, `suffix=`, `fortran_prefix=` and `fortran_suffix=` are
rejected on `auto` too, from every source: each word `auto` tries carries
its own decoration, so the key could never mean one thing. Both refusals are
`bad_value`; an environment or config-file entry is dropped with a Warning naming the key.
A word in a run-time `auto_order` may be `preload`: it then goes through the `preload`
source as a named `preload` does (the compiled-in table never holds it).

`auto_order` comes from, highest first:

1. the run-time `auto_order` field, per width, under the usual source precedence
   (§1.1; `explain` reports its source);
2. `-DBLASIUS_AUTO_ORDER=<words>` at build time, which replaces this platform's row
   for every cpu vendor; an empty value empties it, so `auto` lands on the Baseline
   provider (`explain` reports source `auto`);
3. the compiled-in table (source `auto`), which published builds keep:

| Platform | Order |
|---|---|
| Linux x86_64, Intel (`cpuid`) | `mkl` |
| Linux x86_64, AMD | `aocl`, then `mkl` |
| Linux x86_64, other | none |
| Linux aarch64 | `armpl` |
| macOS arm64 | `accelerate` |
| macOS x86_64 | none |

An Application override `provider = auto` after resolution is a Swap to the best
available provider, over the `auto_order` in effect then. Sparse takes no part: `auto`
on a sparse Slot uses the built-in reference provider.

### 2.3 Ranking this machine's providers: `blasius bench`

`blasius bench` measures the providers a machine has and prints a Best-available
search order for them (ADR 0007). It changes no configuration unless asked: `--write`
puts the lines in the file that config discovery step (2) reads,
`<directory of libblasius>/../etc/blasius/blasius.toml` (a CMake install's
`<prefix>/etc/blasius/`, a wheel's `site-packages/blasius/etc/blasius/`) or the one
in the build's `BLASIUS_CONFIG_DIR`, and
`--write=PATH` puts them in `PATH`. It ships with the CMake package (`bin/`) and the
wheel (the `blasius` console script); `-DBLASIUS_BENCH_ON_INSTALL=ON` runs it
at the end of `cmake --install` ([CMake options](BUILDING.md#cmake-options)).

```sh
taskset -c 0-7 blasius bench          # rank and print; nothing is written
blasius bench --write                 # also update <prefix>/etc/blasius/blasius.toml
blasius bench --write=./blasius.toml --budget 20 --routines dgemm,dgetrf
```

- **What it measures.** For each width, the Baseline provider and every provider word
  this platform has (`openblas`, `scipy-openblas`, `netlib`, `mkl`, `aocl`, `armpl`,
  `accelerate`), each found through the usual discovery (§1.2); `--providers` narrows
  the list. A word that discovery can't find, or that fails to load, is listed as not
  available, with the reason. A width with no Baseline provider (a build with one
  Shipped baseline width) is skipped. The workload is `dgemm`, `dgetrf`, `dgeqrf`, `dsyevd` and `dgesdd` at
  orders 64, 256 and 1024 (`--routines`, `--sizes`), capped at about a minute per width
  (`--budget SECONDS`, shared by that width's providers; larger sizes are cut first).
- **Isolation and threads.** Each provider runs in its own subprocesses of
  `blasius bench` (a quick load check, then the timed run, so only providers that
  load share the budget), named in that process's environment, with no config file and no
  other `BLASIUS_*` variable, so your configuration doesn't change what is measured.
  Its thread count is pinned by its family's environment variable, never in process
  (a distro OpenBLAS can accept an in-process setting and silently ignore it):
  `OPENBLAS_NUM_THREADS` for OpenBLAS pthreads and the Shipped baseline,
  `MKL_NUM_THREADS` for MKL, `OMP_NUM_THREADS` for the OpenMP family (ArmPL `_mp`).
  The count is the CPUs the process may run on (its affinity mask; `taskset` narrows
  it), or `--threads N`. AOCL and Accelerate have no such variable mapped, so they run at
  their own default count, and the table says so; `netlib` is sequential.
- **Score and ranking.** A provider's score is the geometric mean of its best time per
  routine and size, over the cells the Baseline provider finished. The list starts in
  table order: the words of the effective `auto_order` (the compiled-in table of §2.2
  unless configuration overrides it), then the Baseline provider, then the other words.
  A provider moves ahead of the one before it only if it is at least 5% faster;
  otherwise the table order holds. Providers ranked below the Baseline provider are
  dropped, so a word outside the table (`openblas`, `scipy-openblas`, `netlib`) earns
  a place only by beating the Baseline provider by 5%. A provider that can't finish
  the Baseline provider's cells within its share of the budget ranks last.
- **Output.** It always prints the table and the config lines, for example:

  ```toml
  dense.lp64.provider = "auto"
  dense.lp64.auto_order = ["mkl"]
  dense.ilp64.provider = "auto"
  dense.ilp64.auto_order = ["mkl"]
  ```

  `--write` replaces only those `dense.<width>.provider` and `dense.<width>.auto_order`
  lines (appending them when absent) and keeps every other line and comment
  byte-identical; a provider line that already says `auto` with keys
  (`auto,threading=serial`) keeps them. If the target can't be written, `--write`
  fails and prints the lines to add by hand. An empty `auto_order` is written as
  `[]`: `auto` then lands on the Baseline provider. Since the order holds words,
  uninstalling the winner falls through to the next. `BLASIUS_CONFIG`, when set, is
  read instead of the written file, and `blasius bench` says so.
- **Python.** The console script hands on the lib dirs of installed
  `scipy-openblas32` / `scipy-openblas64` and `mkl` wheels, so `scipy-openblas` and `mkl` are
  measured as they are found after `import blasius`. The `blasius` executable on its own
  (CMake install) reaches `scipy-openblas` only by explicit path, so not by word, and a
  pip-installed oneMKL through `MKLROOT`.
- **Dense only**: sparse takes no part. The score reflects this fixed workload, not
  your program's.

## 3. Adding a provider

Three steps, no mangler changes:

1. **Facts** - add a `[providers.<id>]` table to
   [presets/providers.toml](../presets/providers.toml): the word, the platforms it
   exists on, one `[[providers.<id>.artifacts]]` per shared or static variant and
   width with its file names and `c_prefix`/`c_suffix`, the thread-control kind and
   OpenMP family. A provider that loads its own layers at run time (as MKL does) also
   needs a `prime` hook and a `layers` list naming those files
   ([§1.3](#13-what-blasius-rebinds-for-a-provider-linux)). Run `python3 tools/gen_presets.py` and commit the regenerated
   `presets/generated/` files; a fact nobody established is listed in `unverified`,
   not guessed.

2. **Registry** - a provider is opt-in by name: it is not added to Default search
   (the Default search is the Baseline provider, then the Shipped baseline). Its
   discovery knowledge lives in the facts file: a `discovery` list per platform and
   a `width_by` (see the header of the facts file). Each discovery location needs a
   `source`: free text saying how the location was established, such as a vendor-doc URL,
   `measured: ...`, or a section of these docs. A platform with `support = "pending"` needs a
   `support_reason` saying why.

3. **Tests** - extend `test_symbol_modifer.cpp` with the expected mangled names; if
   the provider is commonly installed, consider adding its soname to the optional
   system-BLAS probe in `test_cblas_correctness.cpp`.

If a provider's convention cannot be expressed as `prefix + base + suffix`
(none known so far), the mangler gains a rule - that is the one place transformation
logic lives.

## 4. Support and tests

### 4.1 Licence facts

The licence rule: a provider you name may pull in GPL or LGPL libraries only where
they carry a runtime exception, and only where the build declares that provider
supported ([LICENSING.md](LICENSING.md)). The facts are in `presets/providers.toml`, each
with a reason, and reach `cells.json` as cell status and `requires`:

| Provider | Platforms | Status | Why |
|----------|-----------|--------|-----|
| `scipy-openblas` | Linux x86_64, macOS | excluded | Its bundled `libgfortran` needs the bundled `libquadmath` (LGPL-2.1-or-later, no runtime exception). To be re-measured if openblas-libs#281 drops `libgfortran` |
| `scipy-openblas` | Linux aarch64 | supported | The wheel bundles `libgfortran` only |
| `openblas` (system) | all | supported, `requires libgfortran>=13` | |
| `netlib` | Linux | supported, `requires libgfortran>=13` | |

The **`libgfortran` floor is GCC 13**: a `libgfortran` from GCC 12 and older needs
`libquadmath`, one from GCC 13 and newer doesn't (measured, LICENSING.md). Older
distributions (Ubuntu 22.04, Debian 12, RHEL and Alma 8 and 9) are documented as
unsupported for system OpenBLAS and netlib. An exclusion governs only declared
support (cells, tests, docs): naming the provider still loads it, and BLASius never
inspects a provider's dependencies at run time. The generator rejects a floor
or an exclusion without a reason.

### 4.2 The fixture provider (tests only)

[src/mgr/test_provider.c](../src/mgr/test_provider.c) is a miniature provider built as
a MODULE library so the suite exercises the full load→mangle→resolve→dispatch chain
with no BLAS installed:

- **Convention:** scipy-style, `scipy_cblas_*` (LP64) and `scipy_cblas_*64_`
  (ILP64): the most mangled convention BLASius supports, so both prefix and suffix paths
  stay covered.
- **Surface:** representative L1/L2/L3 subset (`sdot`, `ddot`, `daxpy`, `dnrm2`,
  `dasum`, `idamax`, `zaxpy`, `dgemv`, `dger`, `sgemm`, `dgemm`), each in both
  widths, sharing widest-type reference loops, plus `LAPACKE_dgesv`.
- **Deliberately partial:** row-major, no-transpose, positive increments only.
  That is enough to prove dispatch correctness; it is not a BLAS.

A separate optional test validates against a real system OpenBLAS, and skips itself when
none is installed.

## 5. Provider-specific notes

- **OpenBLAS** (`openblas`): on a pthreads build the unified endpoint (`blasius_set_num_threads`) calls
  `openblas_set_num_threads`; on an OpenMP build it sets the count on the OpenMP runtime that
  serves the library. `OPENBLAS_NUM_THREADS` still works as the provider-native fallback on a
  pthreads build; an OpenMP build reads `OMP_NUM_THREADS` instead. Supported with a
  `libgfortran` floor.
- **scipy-openblas** (`scipy-openblas`, PyPI wheels `scipy-openblas32` / `scipy-openblas64`):
  pthreads threading, and a `scipy_` prefix so that it can coexist with other BLASes in one
  process. Supported on Linux aarch64 only ([Licence facts](#41-licence-facts)).
- **netlib reference** (`netlib`, Linux): sequential; correctness baseline, not performance. Its thread control
  is `none`, so a requested count changes nothing. Supported with the same `libgfortran` floor.
- **oneMKL** (`mkl`, Linux x86_64): prefer `libmkl_rt.so`; the unified endpoint drives
  `MKL_Set_Num_Threads`. The threading *layer* stays MKL's own choice (`MKL_THREADING_LAYER`). ILP64 needs oneMKL
  2022.2.0 or newer, the first with CBLAS and LAPACKE `_64` names.
- **AOCL** (`aocl`, Linux x86_64): `libflame.so` serves both CBLAS and LAPACKE, through the
  `libblis-mt` it depends on. The width is chosen by directory (`lib_LP64` or `lib_ILP64`),
  and both export the same names, so AOCL can serve only one width in a process: the
  second is refused (`BLASIUS_STATUS_REFUSED_SAME_NAMES_BOTH_WIDTHS`). Thread control sets both
  AOCL-BLAS's count and `libflame`'s, on each calling thread. See
  [AOCL as a provider](findings/aocl-provider.md), and the caveat below.
- **ArmPL** (`armpl`, Linux aarch64 and macOS on Apple Silicon): opt-in, never the baseline, because
  of its licence terms. Both widths export the same names, so it can serve only one in a process. It
  has no thread-count call of its own: a requested count goes to the OpenMP runtime that serves it.
  On Linux it has run under emulation (qemu) only, and on Apple Silicon only in standalone probes. See
  [ArmPL as a provider](findings/armpl-provider.md), and [§1.2](#12-finding-a-provider-words-library)
  for its OpenMP runtime.
- **Accelerate** (`accelerate`, macOS 15 or later): opened by its framework path, under the
  `$NEWLAPACK` (LP64) and `$NEWLAPACK$ILP64` names, both from one load. It has no LAPACKE, so
  LAPACKE goes through the Adapter. Its thread control is single- or multi-threaded, never a
  count. Tested through BLASius on macOS 15.8.5 on an Intel Mac, at both widths: products, LAPACK
  solves and a singular value decomposition by their C and their Fortran names, REAL and COMPLEX
  functions, Reference-LAPACK's BLAS and LAPACK test programs, and a Swap to it and back. On Apple
  Silicon only standalone probes have run ([macOS arm64 smoke test](findings/macos-arm64-smoke.md),
  [Apple Accelerate as a provider](findings/accelerate-provider.md)). macOS 15's
  Accelerate lacks `?gemmtr`, `scabs1` and `dcabs1` in BLAS, and in LAPACK the
  extra-precise `*rfsx` and `*svxx` and the test-matrix generators (`?lagge` and the like).
  By their Fortran names it also lacks `?larf1f`, `?larf1l`, `sroundup_lwork`, `droundup_lwork`,
  `second`, `dsecnd`, `lsame` and `xerbla_array`. Those are Gaps, which go to the Baseline provider.
  Its Fortran names are not told how long a CHARACTER argument is. That matters only to a program that
  calls `XERBLA` itself: the message goes on past the routine's name to the next zero byte. Its `sswap`
  and `dswap` end the program when an increment is 0, which the reference BLAS allows.

### 5.1 AOCL and calling threads that exit

**A thread that calls a task-using LAPACK routine and then exits can crash the process when
LLVM `libomp` serves AOCL.** AMD's AOCL binaries bring their own `libomp`, so they are
affected, with or without BLASius.

The cause is a use-after-free in `libomp`
([llvm/llvm-project#42708](https://github.com/llvm/llvm-project/issues/42708), open). When a
thread exits, `libomp` frees the memory its OpenMP tasks came from, while worker threads may
still hold blocks of it. The crash shows up in `___kmp_fast_free`, on a worker, in a later
call. It needs three things at once: LLVM `libomp` serving the provider, a routine that
creates OpenMP tasks, and a calling thread that exits while other threads keep calling such
routines. In AOCL 5.3 the routines that create tasks are the `dsyev` family (the
double-precision symmetric eigensolvers that reduce through `dsytrd`), the two-stage
eigensolvers, and a tiled Cholesky. AOCL-BLAS creates none. Only `dsyev` has been run; the
rest of the list comes from AOCL's sources.

Workarounds, any one of which is enough:

- Keep the threads that call LAPACK alive: a thread pool, not a thread per call.
- Use a GCC-built AOCL, which runs on `libgomp`, and don't preload an LLVM `libomp`.
- Set `KMP_TASKING=0` in the environment before the runtime starts. It runs tasks in the
  thread that creates them, for every LLVM-family runtime in the process; what it costs
  `dsyev` has not been measured. BLASius never sets it.
- Set `OMP_NUM_THREADS=1`.

A newer LLVM `libomp` does not help (23.1.1 has the defect), and neither does another
allocator: `tcmalloc` hid the crash in one workload and not in another. The measurements are
in [AOCL and the LLVM `libomp` thread-exit crash](findings/aocl-libomp-crash.md).
