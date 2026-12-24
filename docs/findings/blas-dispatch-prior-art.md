<!-- SPDX-License-Identifier: Apache-2.0 -->
# Prior art: libblastrampoline and threadpoolctl

## Question

Two permissively licensed projects already sit where BLASius sits. libblastrampoline (MIT) forwards BLAS and LAPACK calls to a provider chosen at run time. threadpoolctl (BSD-3-Clause) finds the BLAS and OpenMP libraries loaded in a Python process and limits their thread counts. What have they solved that BLASius should copy or avoid: exported names, isolation, mixed widths, run-time switching, configuration, missing routines and thread control? And does threadpoolctl see BLASius's renamed Shipped baseline?

## System

- libblastrampoline 5.16.0, read at commit `59700e7`, with its issue tracker.
- threadpoolctl 3.1.0, 3.5.0, 3.6.0, 3.7.0 and 3.8.0 from PyPI, and the development version at commit `13b1a12` (3.9.0.dev0), with its changelog and documentation.
- Measurements: Linux x86_64, one process per run pinned to 4 physical cores. Providers: system OpenBLAS 0.3.34 (OpenMP build, `libgomp`), scipy-openblas32 (pthreads build), and MKL 2026.1 `libmkl_rt.so.3`.

## Method

**libblastrampoline** was read, not run: its loader, width and suffix autodetection, `RTLD_DEEPBIND` handling, forwarding-table update, configuration, default handler and thread setters, plus the issues it links for each.

**threadpoolctl** was measured with two stand-ins for the Shipped baseline:

- **plain**: a byte copy of system OpenBLAS (OpenMP) renamed `libblasius_openblas_lp64.so`, opened `RTLD_LOCAL`, with plain symbol names;
- **prefixed**: a `libblasius_openblas_lp64.so` exporting only `blasius_lp64_openblas_*` and `blasius_lp64_cblas_dgemm`, forwarding to a provider copy stored under a name no controller matches, behind a `libblasius.so` stub that exports `blasius_get_num_threads` and `blasius_set_num_threads`.

Each run imports one threadpoolctl release in a fresh process, loads a stand-in, reads `threadpool_info()`, then makes the first `dgemm` (n = 2500) either inside `threadpool_limits(1)` or outside it. Busy threads are counted from the per-thread CPU ticks in `/proc/self/task/*/stat` that grew during the call, so no timing is involved. The cases: plain; prefixed; prefixed plus a registered controller matching `libblasius_openblas_` with `blasius_lp64_` symbol affixes; prefixed plus a controller matching `libblasius.` and calling `blasius_{get,set}_num_threads`; and the same controller matching the bare prefix `libblasius`. Each case ran on every release (controller cases from 3.5.0, since `register()` arrived in 3.2.0), with the limit on and off: 60 runs. The prefixed cases were rerun with the pthreads provider behind the stand-in on 3.8.0. A separate run on 3.6.0 and 3.8.0 checked `KMP_DUPLICATE_LIB_OK` before and after `import threadpoolctl`, and which MKL setter threadpoolctl calls, with `libmkl_rt.so.3` opened `RTLD_LOCAL`.

## Results

### libblastrampoline against BLASius

| Topic | libblastrampoline 5.16.0 |
|---|---|
| Exported names | Plain Fortran, `cblas_*` and `LAPACKE_*` names (5,390, from OpenBLAS's symbol list), plus an ILP64 copy of each with `64_` appended (`dgemm_64_`, `cblas_dgemm64_`). Assembly trampolines jump through a per-symbol pointer. No prefixed names |
| Provider isolation | `dlopen(RTLD_NOW \| RTLD_LOCAL \| RTLD_DEEPBIND)`. `LBT_USE_RTLD_DEEPBIND=0` turns it off for sanitizers (libblastrampoline#47), after which it refuses an unsuffixed ILP64 library next to an LP64 one. Never forwards to its own trampolines |
| LP64 and ILP64 | One library, two forwarding tables. Width is autodetected by calling `isamax_` with `n = 0xffffffff00000003`, falling back to `dpotrf_` or `ilaver_`; the suffix is autodetected from a list (`""`, `_`, `64_`, `_64`, `$NEWLAPACK$ILP64`, …) or given as a hint |
| Run-time change | `lbt_forward(lib, clear, verbose, suffix_hint)` rewrites per-symbol pointers in place; `clear=0` layers libraries. Writers are unlocked unless built thread-safe, readers never lock. Old libraries are never closed, so an in-flight call finishes on old code, but a multi-routine operation can see a mix of providers during an update (libblastrampoline#28) |
| Configuration | Environment only (`LBT_DEFAULT_LIBS`, `LBT_STRICT`, `LBT_VERBOSE`, `LBT_USE_RTLD_DEEPBIND`, `LBT_FORCE_CBLAS`), then a compile-time fallback list, then the run-time API. Loads eagerly in a constructor. No configuration file, no per-field merge, and no `secure_getenv` for path-bearing variables |
| Missing routine | Unset slots point to a handler that prints an error and returns garbage; `LBT_STRICT=1` prints and calls `exit(1)`; `lbt_set_default_func` replaces the handler. No fallback provider |
| Thread control | `lbt_set_num_threads(n)` calls every known vendor setter in every loaded library (OpenBLAS, BLIS, NVPL, MKL's BLAS and LAPACK domains, Accelerate `BLASSetThreading` on/off); get returns the maximum. No OpenMP or ArmPL path, no scope reporting, and per-library control was declined (libblastrampoline#70) |

Failures in its tracker worth designing around: `DEEPBIND` against sanitizers (libblastrampoline#47) and against preloaded jemalloc or mimalloc, which abort at exit in `libgfortran`'s `free` (julia#46298, open since 2022); the width probe killing a BLAS that stops on invalid input (libblastrampoline#101); ILP64 libraries with plain names (libblastrampoline#95, libblastrampoline#161); a library calling `exit` (libblastrampoline#100, libblastrampoline#14).

### threadpoolctl and the renamed baseline (measured)

| Case | Releases | Detected as BLAS | Busy threads in `dgemm`, unlimited / inside `limits(1)` |
|---|---|---|---|
| plain (OpenMP OpenBLAS, plain symbols) | all six | **no**; only `libgomp`, as openmp | 4 / 1, through the openmp controller's `omp_set_num_threads` on the calling thread; `openblas_get_num_threads` stays 16 |
| prefixed, OpenMP provider | all six | **no** | 4 / 1, the same accident |
| prefixed, pthreads provider | 3.8.0 | **no**, nothing detected | 4 / **4**, no control |
| + controller on `libblasius_openblas_` with `blasius_lp64_` affixes | 3.5.0 to 3.9.0.dev0; pthreads on 3.8.0 | yes | 4 / 1, restored after |
| + controller on `libblasius.` calling `blasius_{get,set}_num_threads` | 3.5.0 to 3.9.0.dev0; pthreads on 3.8.0 | yes | 4 / 1, restored after |
| + controller on bare `libblasius` | 3.5.0, 3.6.0 | yes, with "Exception ignored" tracebacks | 4 / 1 |
| + controller on bare `libblasius` | 3.7.0, 3.8.0, 3.9.0.dev0 | `threadpool_info()` **raises** `AttributeError`; the limited run exits 1 | n/a |

- **Why it misses.** threadpoolctl matches a controller by `basename(path).lower().startswith(prefix)`. Both `libblasius.so` and `libblasius_openblas_lp64.so` start with `libblas`, which the OpenBLAS, BLIS and MKL controllers all list and every release skips unless the file ends in `.dll`. Even under another file name, the OpenBLAS controller only tries symbol prefixes `""` and `scipy_` and suffixes `""`, `64_` and `_64`.
- **Why the bare prefix breaks.** `libblasius` also matches `libblasius_openblas_lp64.so`, which has no `blasius_version`. The controller's constructor queries the version before checking symbols, and from 3.7.0 any exception other than `OSError` escapes.
- **Libraries opened `RTLD_LOCAL` are still visible**: threadpoolctl lists `/proc/self/maps` (3.7.0 and later on Linux) or uses `dl_iterate_phdr`, then opens by path with `RTLD_NOLOAD`. `libmkl_rt.so.3` opened `RTLD_LOCAL` appeared as `mkl`, with `libiomp5` as openmp. A controller for `libblasius.` therefore sits beside the vendor provider's own entry, and the same pool is listed and limited twice.
- **Registration.** A `threadpoolctl.LibController` subclass with `user_api = "blas"`, `filename_prefixes = ("libblasius.",)` and `check_symbols = ("blasius_get_num_threads", "blasius_set_num_threads")`, whose `get_version()` never raises, passed to `threadpoolctl.register()`, works on 3.2.0 and later. On 3.8.0 `register()` clears the controller cache; on 3.5.0 and 3.6.0 it does not, so registration has to happen before anything first calls threadpoolctl.
- **Setter scope.** From 3.7.0 threadpoolctl prefers per-thread setters: 3.6.0 calls `MKL_Set_Num_Threads`, 3.8.0 calls `MKL_Set_Num_Threads_Local` (measured), and OpenMP builds of OpenBLAS go through `omp_set_num_threads`. 3.7.0 added an empirical scope probe that reports `thread_limit_scope` as `current_thread`, `process` or `unknown`. 3.8.0 lets only one "controlling thread" set the process-wide OpenBLAS pthreads pool. Its BLIS controller stays process-wide.
- **`KMP_DUPLICATE_LIB_OK`.** Every release from 3.1.0 to 3.8.0 sets `KMP_DUPLICATE_LIB_OK=True` at import if unset (measured on 3.6.0 and 3.8.0: unset before the import, `"True"` after). Any Intel `libiomp5` or LLVM `libomp` initialised after that import skips the `OMP: Error #15` abort for two runtimes in one process, turning a clean abort into undefined behaviour. From 3.7.0 it warns when `libomp` and `libiomp` are both loaded, on Linux only.

## Conclusion

- libblastrampoline is the closest match to BLASius and differs in the places BLASius chose deliberately: it isolates with `RTLD_DEEPBIND` (whose allocator abort its users hit), probes provider width by calling the provider with crafted arguments, returns garbage for a missing routine by default, updates forwarding pointers one symbol at a time without a lock, and calls every thread setter without reporting scope. BLASius keeps width in preset data, never calls `exit`, never probes a provider with invalid arguments, publishes a whole table per Swap, and serves a Gap from the Baseline provider. libblastrampoline's replaceable default handler is a precedent for a missing-routine hook.
- threadpoolctl does not detect the renamed Shipped baseline in any release from 3.1.0 to 3.9.0.dev0, because its file names start with `libblas`, a prefix every release skips on non-Windows platforms. With an OpenMP baseline the limit works only by accident; with a pthreads baseline it has no effect. A controller registered for `libblasius.` (with the dot) and calling `blasius_{get,set}_num_threads` fixes this on 3.2.0 and later; the bare prefix `libblasius` makes `threadpool_info()` raise from 3.7.0.
- Importing threadpoolctl changes the process's OpenMP failure mode by setting `KMP_DUPLICATE_LIB_OK`.

## Limits

- **All libblastrampoline behaviour was read from source and its issue tracker, not run**, including its behaviour under tcmalloc, jemalloc, mimalloc and the sanitizers (the allocator abort is cited from julia#46298).
- threadpoolctl matching on Windows (where `.dll` names take the `libblas` symbol-check path) and on macOS was not run.
- The stand-ins have the Shipped baseline's file names and symbol shape; the real renamed and localized baseline was not used.
- libblastrampoline's handling of a provider that promotes itself to global scope (MKL's layers) was not run; nothing in its source or documentation addresses it.

## Used by

- [User guide: threadpoolctl](../CONFIGURATION.md#threadpoolctl)
- [ADR 0008: a Gap is served by the Baseline provider](../adr/0008-a-gap-is-served-by-the-baseline-provider.md)
