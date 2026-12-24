# C interface

`<blasius/blasius.h>` declares every CBLAS and LAPACKE routine, and the functions of BLASius itself:
settings, reports and lookups. This page shows one example per task. The
[C API reference](api/c.md) has every function, field and status.

| Task | Section |
|---|---|
| Choose a provider, the threads or another setting | [Configuration from C](#configuration-from-c-blasiusblasius_configh) |
| Find out what is in effect, and why | [Introspection from C](#introspection-from-c-blasiusblasius_runtimeh) |
| Send BLASius's messages to your logger | [Log sink from C](#log-sink-from-c) |
| Find what a provider lacks | [Coverage from C](#coverage-from-c) |
| Find calls that go past BLASius | [Bypass from C](#bypass-from-c) |
| Skip dispatch in a hot loop, or call a provider's own function | [Lookups from C](#lookups-from-c) |
| Open the providers at start-up | [Eager load from C](#eager-load-from-c) |
| Get the integer types right | [Index types](#index-types) |
| Declare the routines without `blasius.h` | [Declaring the routines yourself](#declaring-the-routines-yourself) |

The sparse calls are on [a page of their own](SPARSE.md).

These rules hold for every function here:

- It returns a `blasius_status`, which `blasius_status_string()` names; only the calls that report a
  thread count return that count. It never throws and never aborts, and any thread may call it with no
  lock.
- **Results with strings** land in a buffer you give. Ask for the size with `NULL, 0`, then call again
  with `needed` bytes. If the configuration changed in between, the answer is
  `BLASIUS_STATUS_BUFFER_TOO_SMALL` again, so a careful caller loops.
- Zero-initialise the structs you pass in. Zero means "not stated".

## Configuration from C (`blasius/blasius_config.h`)

Every setting has two functions, because two kinds of code make settings
([ADR 0004](adr/0004-two-programmatic-configuration-tiers.md)):

| Function | Who calls it | Beats |
|---|---|---|
| `blasius_set_<field>`: an **Application override** | The application, for the whole process. A library only when its user explicitly asks | everything |
| `blasius_default_<field>`: a **Consumer default** | A library, to state a preference | only the Default search; the environment and the file win over it |

An application:

```c
blasius_provider_spec mkl = {0};
mkl.name = "mkl";
mkl.threading = BLASIUS_THREADING_SERIAL;
blasius_status st = blasius_set_provider(BLASIUS_DENSE_ALL, &mkl);      /* both widths */

blasius_provider_spec sp = {0};                                         /* a path, with its prefix and suffix */
sp.path = "/venv/lib/libscipy_openblas64_.so";
sp.prefix = "scipy_";
sp.suffix = "64_";
st = blasius_set_provider(BLASIUS_DENSE_ILP64, &sp);

st = blasius_set_on_missing(BLASIUS_ON_MISSING_ABORT);
st = blasius_set_num_threads(8);
```

A library, at its start, before any BLAS call:

```c
blasius_provider_spec acc = {0};
acc.name = "accelerate";
blasius_status st = blasius_default_provider(BLASIUS_DENSE_LP64, &acc);
/* BLASIUS_STATUS_OK
 * BLASIUS_STATUS_SHADOWED:         another library's different default came first, and wins
 * BLASIUS_STATUS_ALREADY_RESOLVED: too late, dense LP64 is in use and keeps its provider */
```

Turn text from a user into a spec with the parser, never by hand:

```c
char storage[256];
blasius_provider_spec spec;
if (blasius_provider_spec_parse("mkl,threading=serial", &spec, storage, sizeof storage, NULL) == BLASIUS_STATUS_OK) {
    (void)blasius_set_provider(BLASIUS_DENSE_LP64, &spec);
}
```

**The fields** are those of the [configuration file](CONFIGURATION.md#environment-variables), with `_`
for `.`: `provider`, `baseline` and `auto_order` for a Slot; `threads`, `on_missing`,
`sparse_on_missing`, `fortran_unserved`, `nancheck`, `row_major`, `load`, `log`, `preload` and
`adapter_pin_libs` for the process. `default_width` has no function. `log_sink` has only functions.

**The Slots** are `BLASIUS_DENSE_LP64`, `BLASIUS_DENSE_ILP64`, `BLASIUS_SPARSE_LP64` and
`BLASIUS_SPARSE_ILP64`. `BLASIUS_DENSE_ALL` and `BLASIUS_SPARSE_ALL` name both widths. A path or
`lib` there is `BLASIUS_STATUS_BAD_VALUE`, because one library can't serve both widths with one
mangling.

### Change the provider while the program runs

A Slot resolves once, at its first call. After that, `blasius_set_provider` is a **Swap**: BLASius
prepares the new provider completely, and only then publishes it. If a step fails, the old provider
goes on serving, and the status says why:

| Status | Meaning |
|---|---|
| `BLASIUS_STATUS_OK` | The Swap is done. New calls reach the new provider |
| `BLASIUS_STATUS_SWAPPED_WITH_BYPASS` | Not a failure. The Swap is done, but the calls of some Consumers [don't follow it](#bypass-from-c) |
| `BLASIUS_STATUS_LIBRARY_NOT_FOUND`, `_SYMBOL_NOT_FOUND`, `_NO_PROVIDER`, `_PROVIDER_FAILURE`, `_ISOLATION_FAILED` | The new provider can't be used |
| `BLASIUS_STATUS_REFUSED_SAME_NAMES_BOTH_WIDTHS`, `_REFUSED_OPENMP_FAMILY` | The new provider can't share the process with one that is there |

- On an `_ALL` Slot it is two Swaps, LP64 then ILP64. If the second fails, the first stays done.
  `blasius_explain` for each Slot shows which width moved.
- `auto` Swaps to the best available provider
  ([PROVIDERS.md §2.2](PROVIDERS.md#22-best-available-search-auto)). On a sparse Slot it is the
  built-in reference provider.
- Swapping back to a provider that was used before costs nothing.
- The other `blasius_set_<field>` functions apply from then on. A `blasius_default_<field>` never
  Swaps.

### Replace the configuration file

```c
blasius_set_config_text("dense.lp64.provider = \"mkl\"\nthreads = 8\n");
blasius_set_config_file("/path/blasius.toml");
```

Either takes the place of [the file BLASius would read](CONFIGURATION.md#where-the-configuration-file-is),
with the rank of a file: the environment still beats it. Call it before anything else of BLASius;
later it returns `BLASIUS_STATUS_ALREADY_RESOLVED`.

## Introspection from C (`blasius/blasius_runtime.h`)

`blasius_get_slot_info` reports the provider of a Slot. It opens nothing, so it is safe to call from
diagnostics:

```c
char buf[1024];
blasius_slot_info info;
if (blasius_get_slot_info(BLASIUS_DENSE_LP64, &info, buf, sizeof buf, NULL) == BLASIUS_STATUS_OK && info.active) {
    printf("%s (%s, prefix '%s'), %llu Swaps\n", info.provider_name, info.library_path, info.prefix,
           (unsigned long long)info.swap_count);
    if (info.last_failure != NULL) {
        printf("last failed Swap: %s: %s\n", blasius_status_string(info.last_failure_status), info.last_failure);
    }
}
```

`blasius_explain` says where a setting came from, and which requests lost to it:

```c
blasius_provenance p;
size_t needed = 0;
if (blasius_explain(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_LP64, &p, NULL, 0, &needed) == BLASIUS_STATUS_BUFFER_TOO_SMALL) {
    void* buf = malloc(needed);
    if (buf != NULL && blasius_explain(BLASIUS_FIELD_PROVIDER, BLASIUS_DENSE_LP64, &p, buf, needed, &needed) == BLASIUS_STATUS_OK) {
        printf("provider = %s (from %s)\n", p.value, p.caller.object ? p.caller.object : "-");
        for (size_t i = 0; i < p.n_shadowed; ++i) {
            printf("  lost: %s (%s)\n", p.shadowed[i].value, p.shadowed[i].detail ? p.shadowed[i].detail : "");
        }
    }
    free(buf);
}
```

`blasius_get_build_info` reports what this `libblasius` was built with.

## Log sink from C

BLASius logs to stderr. A sink sends the records somewhere else, here to `syslog(3)`:

```c
#include <blasius/blasius.h>
#include <syslog.h>

static void to_syslog(void* user, const blasius_log_record* rec) {
    (void)user;
    static const int prio[] = {LOG_ERR, LOG_ERR, LOG_WARNING, LOG_INFO, LOG_DEBUG};
    syslog(prio[rec->level], "blasius: %s", rec->message);
}

/* At start-up: */
openlog("my_app", LOG_PID, LOG_USER);
blasius_set_log_sink(to_syslog, NULL);
```

A record has the fields `level`, `event`, `slot`, `routine`, `provider`, `baseline` and `message`, so a
structured logger can take them as attributes. The pointers are valid only during the call.

- The `log` setting filters first: at `log = error`, a sink sees no Warning.
- A sink may be called from any thread, and from several at once. It must not throw or `longjmp`. It
  may call BLASius's reports, because BLASius holds no lock while it runs.
- A set takes effect for the next record, at any time. Once it returns, the old sink receives nothing
  more, unless the set was made from inside a sink. `NULL` clears it.
- A library uses `blasius_default_log_sink`, so that the application's own sink wins.

## Coverage from C

`blasius_get_coverage` lists what the Active provider of a dense Slot lacks, and who serves it
instead. Ask after a Swap, to find out early:

```c
blasius_coverage cov;
size_t needed = 0;
if (blasius_get_coverage(BLASIUS_DENSE_LP64, &cov, NULL, 0, &needed) == BLASIUS_STATUS_BUFFER_TOO_SMALL) {
    void* buf = malloc(needed);
    if (buf != NULL && blasius_get_coverage(BLASIUS_DENSE_LP64, &cov, buf, needed, &needed) == BLASIUS_STATUS_OK) {
        printf("%s: %zu of %zu native, %zu through the Adapter\n", cov.active_provider, cov.native_count, cov.routine_count,
               cov.adapter_count);
        for (size_t i = 0; i < cov.n_gaps; ++i) {
            printf("  %s -> %s\n", cov.gaps[i].routine, cov.gaps[i].provider ? cov.gaps[i].provider : "unserved");
        }
    }
    free(buf);
}
```

It covers the CBLAS and LAPACKE names, and takes a few milliseconds. Before the Slot's first use it
returns `BLASIUS_STATUS_NO_PROVIDER`. `blasius_get_route` answers for one routine. The routes are:

| Route | Who serves the call |
|---|---|
| `BLASIUS_ROUTE_NATIVE` | the Active provider |
| `BLASIUS_ROUTE_ADAPTER` | an Adapter over the Active provider's Fortran routines |
| `BLASIUS_ROUTE_GAP_BASELINE` | the Baseline provider |
| `BLASIUS_ROUTE_BASELINE_ADAPTER` | [an Adapter over the Baseline provider's Fortran routines](FAILURES.md#gaps-through-the-adapters) |
| `BLASIUS_ROUTE_UNSERVED` | nobody |

## Bypass from C

A **Bypass** is a program or library whose standard names (`cblas_dgemm`) are bound straight to a
provider, so its calls never reach BLASius. You get one in two ways, both chosen when it is built:
a provider ahead of BLASius on its link line, or [`BLASius::override`](CONSUMING.md#linking-the-standard-names)
with a preloaded provider. Those calls cost nothing extra, and give up everything BLASius does: a
Swap doesn't move them, a missing routine isn't sent to the Baseline provider, and the requested
thread count isn't re-applied. Calls through `BLASius::compat`, the prefixed names or the C++
wrapper are never bypassed.

BLASius can't stop a Bypass, but each Swap looks for one. It then returns
`BLASIUS_STATUS_SWAPPED_WITH_BYPASS` and logs a Warning. `blasius_get_bypasses` lists what the last
Swap found:

```c
blasius_bypass_report r;
size_t needed = 0;
if (blasius_get_bypasses(BLASIUS_DENSE_LP64, &r, NULL, 0, &needed) == BLASIUS_STATUS_BUFFER_TOO_SMALL) {
    void* buf = malloc(needed);
    if (buf != NULL && blasius_get_bypasses(BLASIUS_DENSE_LP64, &r, buf, needed, &needed) == BLASIUS_STATUS_OK) {
        for (size_t i = 0; i < r.n_bypasses; ++i) {
            printf("%s -> %s (%zu routines)\n", r.bypasses[i].consumer, r.bypasses[i].object, r.bypasses[i].routines);
        }
    }
    free(buf);
}
```

- A library loaded after a Swap is seen at the next one.
- The search only reads, and is skipped when no library was loaded or unloaded since the last one. In a
  process with about 550 libraries, on x86_64, it took 0.13 ms with no Consumer and 1.1 ms with 50.
- A **static** Bypass leaves nothing to find at run time. `blasius_check_names` warns about it
  [at link time](CONSUMING.md#the-check-for-missing-libraries).
- On macOS, a program binds to the library it was linked against, so `DYLD_INSERT_LIBRARIES` causes no
  Bypass.
- `blasius_scan_bypasses` scans now, and takes in every loaded module whether or not it depends on
  BLASius. It is meant for programs served through a [drop-in library](DROP_IN.md#check-what-is-served),
  and needs Linux.

## Lookups from C

A lookup returns a function pointer that skips dispatch. Cast it to the routine's own type:

```c
typedef void dgemm_t(int, int, int, int, int, int, double, const double*, int, const double*, int, double,
                     double*, int);
void (*fn)(void) = NULL;
if (blasius_lookup("cblas_dgemm", BLASIUS_WIDTH_LP64, &fn) == BLASIUS_STATUS_OK) {
    dgemm_t* dgemm = (dgemm_t*)fn;
    dgemm(102 /* CblasColMajor */, 111 /* CblasNoTrans */, 111, m, n, k, 1.0, a, m, b, k, 0.0, c, m);
}

/* A provider's own extension, by its exported name. */
if (blasius_lookup_raw("MKL_Get_Max_Threads", BLASIUS_WIDTH_LP64, &fn) == BLASIUS_STATUS_OK) { /* ... */ }

/* Another provider's routine, without making it Active. */
blasius_provider_spec mkl = {0};
mkl.name = "mkl";
blasius_status st = blasius_lookup_named(&mkl, BLASIUS_WIDTH_LP64, "cblas_dgemm", &fn);
```

| Function | Finds |
|---|---|
| `blasius_lookup` | what dispatch would call now: the Active provider's routine, or the Baseline provider's for a Gap. The name has no `_64`; the width argument picks it |
| `blasius_lookup_raw` | a symbol of the Active provider, exactly as you spell it |
| `blasius_lookup_named` | a routine of the provider you name, which need not be Active |

- **The pointer stays with its provider.** It does not follow a later Swap. It stays valid for the life
  of the process.
- **It skips the per-thread re-apply of the thread count,** so it runs with whatever count the
  provider has on the calling thread.
- `BLASIUS_STATUS_UNSERVED` means that no provider has the routine. With `on_missing=abort` a routine
  the provider lacks is `BLASIUS_STATUS_SYMBOL_NOT_FOUND` instead.

### Adapter routes and pin slots

If the provider has only Fortran routines, its CBLAS or LAPACKE comes from an
[Adapter](CONFIGURATION.md#where-lapacke-and-cblas-come-from). A lookup then returns a **pinned
Adapter entry**, compiled-in code for that one provider. Each provider you look up this way takes a
slot, and keeps it for the life of the process. A build has 2 slots per index width
([`BLASIUS_ADAPTER_PIN_SLOTS`](BUILDING.md#cmake-options)).

- One slot holds the CBLAS and the LAPACKE entries of a provider. A provider here is its library path,
  Fortran prefix and suffix, `fortran_returns` and width.
- A Baseline provider that serves Gaps through an Adapter takes a slot from the same pool.
- **With no slot left,** the lookup returns `BLASIUS_STATUS_UNSUPPORTED`, and one Warning per process
  names the provider. Ordinary calls are unaffected. `blasius_get_build_info` reports
  `adapter_pin_slots` (0: the build has none) and `adapter_pin_slots_used`.

### More slots: pin libraries

**Opt-in.** A pin library adds one slot to a `libblasius` that is already built. Build it against the
same installed BLASius that you run:

```cmake
project(pins LANGUAGES C CXX)
find_package(BLASius REQUIRED)      # CMAKE_PREFIX_PATH=<prefix>, or BLASius_DIR=$(python -c "import blasius; print(blasius.get_cmake_dir())")
blasius_add_adapter_pin_library(pins)           # a shared pin library, libpins.so
```

Then name it:

```sh
BLASIUS_ADAPTER_PIN_LIBS=/p/libpins_a.so,/p/libpins_b.so ./my_app
```

In `blasius.toml` that is `adapter_pin_libs = ["/p/libpins_a.so", "/p/libpins_b.so"]`, and in code
`blasius_set_adapter_pin_libs(paths, n)`.

- A library is opened when a lookup finds no free slot, never earlier, and each path is tried once.
  Its slot comes after the compiled-in ones, up to 64 per width in all.
- It must come from exactly this BLASius: the same version and the same generated tables. Any other is
  skipped with one Warning that names both.
- The package has the sources only when BLASius was built with `BLASIUS_FORTRAN_ADAPTERS=ON`, the
  default.
- **For a static `libblasius`,** which ignores `adapter_pin_libs`, build the archive with
  `blasius_add_adapter_pin_library(pins STATIC)` and link it: `target_link_libraries(app PRIVATE pins
  BLASius::blasius)`. A program can link one such archive. It has no effect with a shared
  `libblasius`, and is a CMake error on macOS.

## Eager load from C

BLASius opens a provider at its first use. To take that cost at start-up, open every **configured**
Slot now, that is, each one for which some setting names a provider or a baseline:

```c
blasius_slot_status st[4];
size_t n = 0;
if (blasius_load_all(st, 4, &n) == BLASIUS_STATUS_OK) {
    for (size_t i = 0; i < n; ++i) {
        if (st[i].status != BLASIUS_STATUS_OK) { fprintf(stderr, "slot %d: %s\n", (int)st[i].slot, blasius_status_string(st[i].status)); }
    }
}
```

A provider that can't be used falls back as at a first call, and the entry of its Slot has the reason.
The setting `load = eager` does the same at the first BLASius call, and only logs.

## Index types

- Plain names take `blasius_int` (`int`). `_64` names take `blasius_int64` (`int64_t`), and so do the
  sparse 64-bit calls.
- If your other headers spell the 64-bit index `long long`, define `BLASIUS_INT64` as that before the
  include. A type that is not signed and 64 bits wide is a compile error. In C++, use
  [the wrapper](API_CXX.md#64-bit-index-pointers-in-c) instead, whose overloads take either spelling.
- The CBLAS enums are plain `int`, with their usual values (`CblasRowMajor` is 101). Complex values
  use the types in `blasius_types.h`, which have the layout of `double _Complex`.

Either spelling of the 64-bit index links and runs the same. The one difference is under Clang's
UBSan: with `BLASIUS_INT64=long long`, `-fsanitize=function` reports a call to a `_64` routine
**through a function pointer** when both your code and libblasius are built with it. Compile that code
with `-fno-sanitize=function`, or keep `int64_t`.

## Declaring the routines yourself

You don't have to include `blasius.h`. You can declare the routines in your own words, or take them
through `dlsym`, with your own copies of the CBLAS enums or with `std::complex<float>*`. Those
declarations reach the same ABI.

In C++ they are a different *function type*, though. Clang's `-fsanitize=function` (part of
`-fsanitize=undefined`) checks that type on calls through a pointer, and reports `call to function
blasius_cblas_strsm through pointer to incorrect function type`, although the call is sound. It does so
only when both your code and libblasius are built with it. The shipped library isn't. If you build
both sides with UBSan, compile the code with your declarations with `-fno-sanitize=function`.

## Out-of-range values of the public C enums under C++

BLASius's own enums (`blasius_slot`, `blasius_nancheck`, `blasius_sparse_op`, ...) have the fixed
underlying type `int` in C++, so casting any integer to one is well defined. A value that is not a
member of its enum is answered, never guessed at:

| Call | Answer to an out-of-range enum argument |
|---|---|
| A call that returns `blasius_status` | `BLASIUS_STATUS_BAD_VALUE` |
| A sparse call that returns `blasius_sparse_status` (`op`, `layout`, and the fields of a descriptor or hint) | `BLASIUS_SPARSE_INVALID_ARG`; the output is untouched |
| `blasius_sparse_provider_name` (`width`) | `NULL` |

```cpp
blasius_status st = blasius_set_nancheck(static_cast<blasius_nancheck>(7));   // BLASIUS_STATUS_BAD_VALUE
```
