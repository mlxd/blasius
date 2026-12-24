# Choosing and configuring a provider

This page covers every setting of BLASius that needs no code: which provider serves your calls, the
configuration file, the environment variables and the thread count. To make the same settings from
code, see the page for [C](API_C.md), [C++](API_CXX.md), [Python](API_PYTHON.md) or
[Fortran](API_FORTRAN.md#the-fortran-modules).

The quick way, for one run:

```sh
BLASIUS_DENSE_PROVIDER=openblas ./my_app       # by name
BLASIUS_DENSE_PROVIDER=/opt/lib/libfoo.so ./my_app   # by path
blasius info                                   # what this machine gets, and why
```

Dense (BLAS and LAPACK) and sparse each have one **Slot** for 32-bit integers (LP64) and one for
64-bit integers (ILP64). Every Slot has its own provider. Most programs use dense LP64 only.

## Choosing the implementation

When a Slot is first used, BLASius looks at these sources in order. The first that names a provider
wins:

1. **Application override**: a call such as `blasius_set_provider` in the program. Later in the
   program's life the same call changes the provider, which is a **Swap**.
2. **Environment**: a [`BLASIUS_*` variable](#environment-variables).
3. **Configuration file**: [`blasius.toml`](#where-the-configuration-file-is).
4. **Consumer default**: a preference that a library states with `blasius_default_provider`.
5. **Default search**: the Baseline provider, then the **Shipped baseline**. The Baseline provider
   is the Shipped baseline unless `baseline` names another.

Nothing is probed. A system OpenBLAS or an installed oneMKL is used only when something names it,
on every platform. A build with `BLASIUS_BASELINE_LINK=none` has no Shipped baseline: with nothing
named, the first call logs an error that names the settings, and aborts.

A **Bypass** is outside this list: a program whose standard names are bound straight to another
BLAS never reaches BLASius ([API_C.md](API_C.md#bypass-from-c)).

**How to name a provider.** A provider spec is one of these, with optional `key=value` pairs after
commas:

| Form | Example |
|---|---|
| A word | `openblas`, `scipy-openblas`, `netlib`, `mkl`, `aocl`, `armpl`, `accelerate`, `shipped-baseline`; [PROVIDERS.md](PROVIDERS.md#12-finding-a-provider-words-library) says where each is looked for |
| A path, with the prefix and suffix of its names if it has any | `/venv/lib/libscipy_openblas64_.so,prefix=scipy_,suffix=64_` |
| A bare library name for the loader to find (Linux only) | `lib=libopenblas.so.0` |
| Opt-in: the best available provider | `auto` ([PROVIDERS.md](PROVIDERS.md#22-best-available-search-auto)) |
| Opt-in: a preloaded library | `preload` ([below](#ld_preload)) |

The keys are `prefix`, `suffix`, `fortran_prefix`, `fortran_suffix`, `binding`, `lapacke`, `cblas`,
`fortran_returns`, `omp`, `threading` and `backend`. For example, `mkl,threading=serial`. A spec is
taken whole from one source, never merged from several.

**A provider that can't be used.** Opening the library is not enough. One of `cblas_ddot`,
`LAPACKE_dgesv`, the Fortran `dgetrf` or the Fortran `ddot` must resolve under its prefix and
suffix. If not, BLASius logs a Warning and uses the Baseline provider. With `on_missing=abort` that
is a failure instead (sparse can [choose for itself](SPARSE.md#missing-operations-and-providers)).
A Swap that fails returns a status and leaves the old provider in place.

## What a machine gets: `blasius info`

`blasius info` shows, for dense and sparse at each index width, the Active provider, where each
setting came from, and which providers this machine has. It comes with the CMake install (`bin/`)
and the wheel. Run it in the environment the program runs in:

```sh
blasius info
BLASIUS_DENSE_LP64_PROVIDER=mkl blasius info    # try a setting, and see why it isn't taken
```

Its part on one Slot, with `dense.lp64.provider = "openblas"` in a config file:

```text
dense.lp64
  Active provider: libopenblas.so.0  libopenblas.so.0
  Settings:
    dense.lp64.provider = openblas  [config file: /opt/app/etc/blasius/blasius.toml:2]
    dense.lp64.baseline = shipped-baseline  [default]
    dense.lp64.auto_order = mkl  [built-in table]
  Providers:
    shipped-baseline  /opt/app/lib/blasius/libblasius_openblas_lp64.so
    openblas          libopenblas.so.0
    scipy-openblas    not available
    netlib            not available
    mkl               /opt/intel/oneapi/mkl/latest/lib/libmkl_rt.so.2
    aocl              not available
```

- **Active provider** is the provider's name, then its library as it was opened: a path, or a name
  the loader searched for.
- **Settings** show the value and its source. A request that lost is listed under the winner as
  `not used`, with the reason. The process-wide settings come last.
- **Providers** are the words this platform supports, each loaded in a process of its own with your
  `BLASIUS_*` settings left out. A library you name by path shows only as the Active provider.
- **Warnings**, at the end, say why a configured provider wasn't used and where BLASius looked.

A provider that is missing, broken or crashes while loading is reported, and the exit status stays
0. The command reports what a new process gets, so it can't see settings that a program makes from
code; for a running program, set `BLASIUS_LOG=info`. The output is for people and may change. From
a program, call [`blasius_explain` and `blasius_get_slot_info`](API_C.md#introspection-from-c-blasiusblasius_runtimeh), or
`blasius.explain()` in Python.

## Where the configuration file is

BLASius reads one `blasius.toml`, beside the installed library. The other places are opt-ins: each
is read only when you name it, and then the default isn't. Of the opt-ins, the first in this table wins:

| | Place | Chosen |
|---|-------|--------|
| **Default**, CMake install | `<libdir>/../etc/blasius/blasius.toml`, so `<prefix>/etc/blasius/blasius.toml` | nothing to do |
| **Default**, wheel | `site-packages/blasius/etc/blasius/blasius.toml` | nothing to do |
| Opt-in, in code | any file | `blasius_set_config_file("/path/blasius.toml")` ([API_C.md](API_C.md#replace-the-configuration-file)) |
| Opt-in, at run time | any file | `BLASIUS_CONFIG=/path/blasius.toml`; empty: no file |
| Opt-in, when building BLASius | `<directory>/blasius.toml` in place of the default | `-DBLASIUS_CONFIG_DIR=/etc/blasius` |

Without an opt-in, BLASius looks neither in `/etc` nor in the home directory, nor in the current
one. For a file of your own:

```sh
export BLASIUS_CONFIG=$HOME/.config/blasius/blasius.toml
```

For a package that keeps its configuration in `/etc`:

```sh
cmake -S . -B build -DBLASIUS_CONFIG_DIR=/etc/blasius
```

A file that isn't there is no error at the default place or the build's; a missing `BLASIUS_CONFIG`
file logs a Warning. `blasius info` shows which file applies.

A file with the common settings:

```toml
dense.lp64.provider = "mkl"
dense.ilp64.provider = "/venv/lib/libscipy_openblas64_.so,prefix=scipy_,suffix=64_"
threads = 8
log = "info"
```

[`blasius bench`](PROVIDERS.md#23-ranking-this-machines-providers-blasius-bench) measures this
machine's providers and can write the file for you.

## Environment variables

Every key of `blasius.toml` has a variable: `BLASIUS_`, then the key in upper case with `_` for
`.`. So `dense.ilp64.auto_order` is `BLASIUS_DENSE_ILP64_AUTO_ORDER`. An empty variable counts as
not set, except `BLASIUS_CONFIG`, where it means no file.

```sh
BLASIUS_DENSE_LP64_PROVIDER=mkl ./my_app              # 32-bit integers only
BLASIUS_DENSE_ALL_PROVIDER=mkl ./my_app               # both widths
BLASIUS_DENSE_ILP64_PROVIDER=scipy-openblas ./my_app  # the scipy-openblas64 wheel, for a Python program
BLASIUS_LOG=info ./my_app                             # watch provider selection happen
```

**Settings of a Slot.** Each has four forms. For `provider` on dense they are:

| Variable | Key | Sets |
|---|---|---|
| `BLASIUS_DENSE_LP64_PROVIDER`, `BLASIUS_DENSE_ILP64_PROVIDER` | `dense.lp64.provider`, `dense.ilp64.provider` | the width in the name |
| `BLASIUS_DENSE_PROVIDER` | `dense.provider` | **one** width, the default one: LP64, unless `default_width` says ILP64. The other width keeps its own setting |
| `BLASIUS_DENSE_ALL_PROVIDER` | `dense.all.provider` | both widths. A word only, since one path can't serve both |

When several are set, they win in the order of this table. The same forms exist for:

| Setting | Value | Meaning |
|---|---|---|
| `dense.provider` | a provider spec | The provider for BLAS and LAPACK |
| `dense.baseline` | a provider spec, not `auto` | The Baseline provider, which serves what the Active provider lacks (a Gap) |
| `dense.auto_order` | provider words: `["mkl", "openblas"]`, or `mkl,openblas` in the environment | The order that `auto` tries |
| `sparse.provider` | `mkl`, `aocl`, `reference`, or a path to one of those libraries | The [sparse provider](SPARSE.md#choose-the-provider) |
| `sparse.baseline` | the same | The sparse Baseline provider |

**Settings of the process.**

| Key | Values, the default first | Meaning |
|---|---|---|
| `threads` | unset; 0 or more | The [thread count](#thread-control). 0 is the number of physical cores |
| `on_missing` | `baseline`, `abort` | What happens when a provider lacks a routine or can't be used ([FAILURES.md](FAILURES.md)) |
| `sparse.on_missing` | unset: follow `on_missing`; `baseline`, `abort`, `status` | The same for sparse alone ([SPARSE.md](SPARSE.md#missing-operations-and-providers)) |
| `fortran.unserved` | `info`, `abort` | What a Fortran LAPACK routine that no provider has does, if it has an INFO argument ([FAILURES.md](FAILURES.md#unserved-fortran-routines)) |
| `nancheck` | unset; `on`, `off` | The [NaN check](#nan-check) of LAPACKE |
| `load` | `lazy`, `eager` | Open a provider at its first use, or every configured one at the first BLASius call |
| `log` | `warning`; `off`, `error`, `info`, `debug` | How much BLASius logs |
| `default_width` | `lp64`, `ilp64` | The width that `dense.provider` and the other keys without a width set. File and environment only |
| `preload` | `named`, `global`, `none` | What the [`preload` source](#ld_preload) reads |
| `adapter_pin_libs` | empty; library paths | [Pin libraries](API_C.md#more-slots-pin-libraries) for lookups |
| `row_major` | `exact`, `fast` | Recorded and reported, but changes no call yet |

`BLASIUS_CONFIG` names the file itself, so it has no key.

The older `BLASIUS_BLAS_LIB`, `BLASIUS_BLAS_PREFIX`, `BLASIUS_BLAS_SUFFIX`,
`BLASIUS_INDEX_WIDTH`, `BLASIUS_SPARSE_BACKEND` and `BLASIUS_SPARSE_MKL_LIB` still
work and log a deprecation; `BLASIUS_THREADING` is ignored.

## Thread control

One call sets the thread count for every provider:

```c
blasius_set_num_threads(8);         /* or threads = 8 in blasius.toml, or BLASIUS_THREADS=8 */
int n = blasius_get_num_threads();  /* 8; 0 when nobody has asked for a count */
```

It is one **requested count** for the whole process: both widths, every provider, and every thread
that calls through BLASius. You can set it before any provider is loaded, and it stays in force
after a Swap.

- **Until you request a count,** BLASius calls no setter. Each provider's own default and variables
  (`OPENBLAS_NUM_THREADS`, `MKL_NUM_THREADS`, `OMP_NUM_THREADS`) apply.
- **0** means the physical cores in the process's CPU affinity mask, worked out when it is applied.
- **Statuses.** `BLASIUS_STATUS_BAD_VALUE` for a negative count, which is not recorded.
  `BLASIUS_STATUS_UNSUPPORTED` when providers are Active and none can be controlled; the count is
  still recorded for later providers.
- **A tool that saves and restores the count** should read `blasius_get_effective_num_threads()`,
  which is never 0: without a request it is the provider's own count.

What each provider does with the count:

| Provider | Count N |
|---|---|
| OpenBLAS with its own threads, the Shipped baseline, oneMKL (INTEL and GNU layers) | set once for the process |
| OpenMP-served providers (an OpenBLAS built with OpenMP, ArmPL `_mp`), AOCL | set on each calling thread, at its next call |
| Accelerate | N = 1 is single-threaded. N > 1 is multi-threaded, and Accelerate chooses the count |
| netlib, sequential or TBB oneMKL, a `serial` Shipped baseline | nothing to control |

`blasius_get_slot_info` reports which of these a Slot has (`thread_control`, `control_kind`,
`serving_runtime`). How the count reaches each thread is in
[ARCHITECTURE.md](ARCHITECTURE.md), section 6.5.

**With OpenMP in your own program:**

- With an OpenMP-served provider, the count becomes the calling thread's OpenMP count. It also
  shapes your own later `#pragma omp parallel` regions on that thread. Your own
  `omp_set_num_threads` overrides it until the next set, Swap or `fork()`.
- **One LLVM-family OpenMP runtime per process.** Two of them (LLVM `libomp`, Intel `libiomp5`, or
  two copies of `libomp`) abort a process when both start. BLASius refuses a provider that would
  start a second one, with `BLASIUS_STATUS_REFUSED_OPENMP_FAMILY`, and keeps the old provider;
  `auto` skips it. `KMP_DUPLICATE_LIB_OK` changes nothing. `libgomp` beside one of them is fine, so
  `MKL_THREADING_LAYER=GNU` lets oneMKL and AOCL share a process.
- **After `fork()`,** the count is applied again in the child. A provider on `libgomp` hangs in a
  child that was forked after its threads started: fork before the first threaded call, or use
  `spawn`.
- **AOCL and threads that exit:** a defect in LLVM `libomp` can crash the process. See
  [PROVIDERS.md §5.1](PROVIDERS.md#51-aocl-and-calling-threads-that-exit).

[ADOPTING.md §8](ADOPTING.md#8-threads-and-openmp) covers calls from inside your own parallel
regions.

### threadpoolctl

`import blasius` makes [threadpoolctl](https://github.com/joblib/threadpoolctl) (3.2.0 or
later) list and limit BLASius, so scikit-learn and other tools that cap BLAS threads with
`threadpool_limits` reach it. threadpoolctl is optional: `import blasius` never imports it and
works without it.

```text
>>> from threadpoolctl import threadpool_info, threadpool_limits
>>> [e["internal_api"] for e in threadpool_info() if e["user_api"] == "blas"]
['blasius']
>>> with threadpool_limits(2):
...     pass            # blasius.get_num_threads() is 2 here, on every thread
```

- After the block, BLASius holds the count that was in effect before it. If nobody had requested
  one, it now holds an explicit request for that same number.
- An MKL that BLASius opened is listed twice, as `mkl` and as `blasius`, because threadpoolctl finds
  it too. `threadpool_limits` sets both to the same N.
- With free-threaded Python, concurrent `threadpool_limits` calls from several threads race: the
  last one wins.
- Only the `libblasius` that the `blasius` package loaded is driven. A second one in the process
  would be listed, but reported through the first.

## NaN check

`nancheck = on | off` is process-wide. Unset (the default), BLASius leaves every
provider's LAPACKE NaN check alone, and the LAPACKE Adapter behaves like netlib (on, unless
`LAPACKE_NANCHECK=0`). Set, it applies to the Adapter, to each provider when it is prepared
(through its own `LAPACKE_set_nancheck`, if it exports one) and to the Baseline
provider before its first use. `LAPACKE_set_nancheck(flag)` is not dispatched: it sets
`nancheck` as an Application override, applied at once. `LAPACKE_get_nancheck()` returns the
effective value: the field when set, else the Adapter's netlib default.

## `LD_PRELOAD`

**Opt-in.** Preloading a BLAS changes nothing on its own, because `libblasius` exports no
unprefixed names ([ADR 0002](adr/0002-prefixed-exports-with-compat-libraries.md)). To use the
preloaded library as the provider, select the `preload` source:

```sh
# Both widths from an MKL preload (the mkl preset gives LP64 plain and ILP64 `_64` names):
LD_PRELOAD=libmkl_rt.so.3 BLASIUS_DENSE_ALL_PROVIDER=preload ./app
# A preload no preset recognises is taken only at a width stated for it:
LD_PRELOAD=/opt/myblas/libmyblas64.so BLASIUS_DENSE_ILP64_PROVIDER=preload ./app
```

It is then an ordinary provider: a Swap, Gaps and thread control work, and introspection reports the
Binding mode `preload` and the object's path. On macOS the variable is `DYLD_INSERT_LIBRARIES`.
Windows has no preload source.

A program that links [`BLASius::override`](CONSUMING.md#linking-the-standard-names) is different:
there a preloaded BLAS wins at zero cost with no configuration, as a Bypass.

- **Selecting it.** The `provider` is the word `preload`, or a spec with `binding=preload`, such as
  `openblas,binding=preload`, or a path with `binding=preload` to name one object. The usual
  precedence applies.
- **Width, prefix and suffix** come from the preset that lists the object's file name or soname
  (`libopenblas.so.0` is LP64, `libopenblas64_.so.0` ILP64), with a stated `prefix=` or `suffix=`
  over the preset's. An object that no preset recognises is taken only at a width named for it
  (`dense.ilp64.provider`), with plain names unless the spec says otherwise. The width is never
  probed.
- **When it is preloaded but not selected,** BLASius logs one Warning that names the object, and
  `blasius_get_bypasses` lists the Consumers whose standard names bind to it. When it is the Active
  provider, a Consumer bound straight to it is no Bypass.
- **Another provider beside it.** While an unprefixed BLAS is preloaded, a second unprefixed
  provider is isolated from it by [rebinding](PROVIDERS.md#13-what-blasius-rebinds-for-a-provider-linux),
  or refused where rebinding is unavailable.
- Not supported: `RTLD_NEXT`, `/etc/ld.so.preload`, `ld.so --preload`.

The process-wide `preload` setting says where the source looks, and on its own changes nothing:

| `preload` | Where the provider comes from |
|-----------|-------------------------------|
| `named` (the default) | the objects in `LD_PRELOAD`, in order. Objects that define no dense name, and BLASius's own, are skipped |
| `global` | `dlsym(RTLD_DEFAULT)`, skipping BLASius's own objects. Linux only |
| `named,global` | `named`, then `global`, once per width: the first source that yields an object wins the whole width |
| `none` | nothing: a Slot that selects the source falls back like any provider that cannot be used |

A build can leave a source out ([`BLASIUS_PRELOAD_SOURCES`](BUILDING.md#cmake-options)). Asking for
one that isn't there logs a Warning.

## Where LAPACKE and CBLAS come from

You need this section only for a provider that lacks part of the C interface.

If a provider has Fortran BLAS or LAPACK but no CBLAS or LAPACKE of its own, BLASius fills in the C
interface with an **Adapter**: netlib's LAPACKE over the provider's Fortran LAPACK, and a CBLAS
generated from netlib's over its Fortran BLAS. Two keys of the provider spec choose, `lapacke` and
`cblas`:

| Value | Each routine comes from |
|---|---|
| `auto` | the provider's own, else the Adapter, else it is a Gap. The default for a provider loaded by path |
| `native` | the provider's own only; a missing one is a Gap |
| `adapter` | the Adapter, even where the provider has its own |

A provider that BLASius knows by word has its own defaults: `cblas=native` for all of them, and
`lapacke=native` or `auto` ([PROVIDERS.md](PROVIDERS.md#1-where-provider-facts-live)). So a
reference `libblas` with no `libcblas` works with no flag when you give its path:

```sh
BLASIUS_DENSE_PROVIDER=/opt/lib/libfortranblas.so ./my_app
BLASIUS_DENSE_PROVIDER=/opt/lib/libfoo.so,lapacke=native ./my_app
```

A provider that serves no LAPACKE at all, or no CBLAS at all, is still accepted, also under
`on_missing=abort`. BLASius logs one Warning that names the provider, the Slot and the Baseline
provider, and every routine of that part is a Gap. Under `on_missing=abort` each of those Gaps then
aborts when it is called, so ask for the [coverage](API_C.md#coverage-from-c) after a Swap to find
out early.

A Baseline provider has the same two keys, for the Gaps it serves:
[FAILURES.md](FAILURES.md#gaps-through-the-adapters). A bad argument that reaches the CBLAS Adapter
is described [there](FAILURES.md#parameter-errors-through-the-cblas-adapter) too.

### How Fortran functions return

Compilers disagree on how a Fortran *function* (`slange_`, `cdotc_`) hands back its result. The
Adapters must know which way the provider was built. The key is `fortran_returns`:

| Value | REAL results | COMPLEX results | State it for |
|---|---|---|---|
| `gnu` (the default) | `float` | in registers, like C `_Complex` | gfortran and LLVM Flang builds |
| `intel` | `float` | through a hidden first pointer argument | a provider built with Intel's Fortran compilers in their default mode; an AOCL built with AOCC: `aocl,fortran_returns=intel` |
| `f2c` | widened to `double` | through a hidden first pointer argument | a library built by f2c or g77, or with gfortran's `-ff2c` (CLAPACK, old reference builds) |

BLASius never probes it. A wrong value reads a garbage REAL result, or shifts every argument of a
COMPLEX function. Subroutines are unaffected. The `mkl` and `accelerate` presets state `intel`, and
every other preset states `gnu`. With `MKL_INTERFACE_LAYER=GNU` in the environment oneMKL follows
`gnu`, so state `mkl,fortran_returns=gnu` if you also choose `cblas=adapter`.
