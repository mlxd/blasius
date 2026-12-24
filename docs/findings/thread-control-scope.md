<!-- SPDX-License-Identifier: Apache-2.0 -->
# Thread-control scope per provider family

## Question

BLASius offers one call to set the thread count. Each provider family has its own setters. For each family: does a `set` reach every thread, only threads that have not yet called the provider, or only the calling thread? Does it take a count or an on/off switch, and what does the getter report? When is each environment variable read? What happens when the provider is called from inside a Consumer's own OpenMP parallel region, and which OpenMP runtime then serves it? What survives `fork()`? And what do the answers mean for a pthreads or an OpenMP Shipped baseline?

## System

- Linux x86_64, AMD Zen 3, 8 physical cores; every case pinned to cores 0–7, so the unset default count is 8.
- Providers: scipy-openblas32 and scipy-openblas64 (pthreads builds); system OpenBLAS 0.3.34 (OpenMP build, on `libgomp`); conda-forge OpenBLAS 0.3.33 and 0.3.34 OpenMP builds, run on `libgomp` and with `libgomp.so.1` resolved to LLVM `libomp` 23.1.1 (the layout conda-forge and Homebrew use); MKL 2026.1 `libmkl_rt` on each threading layer; AOCL 5.3 BLIS and `libflame` on the `libomp` its wheel bundles.
- OpenMP runtimes alone: `libgomp` 16.2.1, LLVM `libomp` 23.1.1, AOCL's `libomp`, Intel `libiomp5` 2026.1. A plain OpenMP provider and a Consumer stand-in, built once per runtime. gperftools `tcmalloc`; GCC TSan.

## Method

A C probe opens one provider, resolves a setter, its getters and a level-3 workload (`dgemm` at n = 2400, 4 times; `dgetrf` at n = 5000, twice, for `libflame`; a plain parallel region for the bare runtimes), and runs one scenario per process. A measurement snapshots the on-CPU nanoseconds of every task in `/proc/self/task/*/schedstat`, runs the workload on one thread, and counts the tasks that did at least 20% of the busiest task's CPU time. That count, "used", is the number of threads the provider ran; it does not depend on wall-clock time. The getter is read on the same thread just before and after.

- **Scope:** `set(3)` (`set(5)` for `libflame`) made on the caller, then observed on the caller; on a thread that existed and had already called the provider (warm); on one that existed and had not (cold); on one created after the set; and a set from a non-main thread observed from main. LLVM `libomp` keeps workers from a shrunken team spinning for `KMP_BLOCKTIME` (200 ms), so the `libflame` rows and the OpenBLAS-on-`libomp` rows use `KMP_BLOCKTIME=0`.
- **Environment:** each variable set at exec, by `setenv` before `dlopen`, after `dlopen` but before the first call, or after the first threaded call.
- **Nested:** the Consumer stand-in, with its runtime loaded first, runs `#pragma omp parallel num_threads(4)` and every thread calls the provider. "Busy" counts the tasks doing work during the region. The probe prints which library a newly opened object's `GOMP_parallel` and `__kmpc_fork_call` bind to, and every OpenMP runtime mapped. A 180 s limit marks a hang.
- **`fork()`:** the parent warms the pool, forks, and the child makes two level-3 calls; also under `LD_PRELOAD` `tcmalloc` and under TSan.

## Results

### Scope of `set`

Cells are the threads the provider ran on that thread's next level-3 call after `set(3)`, default 8.

| Family | Setter | Caller | Warm | Cold | Created after |
|---|---|---|---|---|---|
| OpenBLAS pthreads | `openblas_set_num_threads` | 3 | 3 | 3 | 3 |
| same | `openblas_set_num_threads_local` | 3 | 3 | 3 | 3 (process-wide despite the name) |
| OpenBLAS OpenMP 0.3.34 | `openblas_set_num_threads` | 3 | 3 | 3 | 3 |
| OpenBLAS OpenMP 0.3.33 | `openblas_set_num_threads` | **8** | 8 | 8 | 8 |
| OpenBLAS OpenMP, either | `omp_set_num_threads` | 3 | 8 | 8 | 8 |
| `libgomp`, LLVM `libomp`, AOCL `libomp`, `libiomp5` | `omp_set_num_threads` | 3 | 8 | 8 | 8 |
| MKL INTEL and GNU | `MKL_Set_Num_Threads` | 3 | 3 | 3 | 3 |
| same | `MKL_Set_Num_Threads_Local`, or `omp_set_num_threads` | 3 | 8 | 8 | 8 |
| MKL SEQUENTIAL | any | 1 | 1 | 1 | 1 |
| MKL TBB | `MKL_Set_Num_Threads` | **8** | not run | not run | not run |
| AOCL BLIS | `bli_thread_set_num_threads` | 3 | **8** | 3 | 3 |
| same | `bli_thread_set_num_threads_local`, or `omp_set_num_threads` | 3 | 8 | 8 | 8 |
| AOCL `libflame` `dgetrf`, `set(5)` | `fla_thread_set_num_threads` | 5 if the caller had already called `libflame`, else **8** | 8 | 8 | 8 |
| same | `bli_thread_set_num_threads` only | 8 | 8 | 8 | 8 |

- Up to 0.3.33, an OpenMP OpenBLAS overrides `openblas_set_num_threads` on its next call. From 0.3.34 the setting sticks process-wide (OpenBLAS pull request 5808).
- In OpenMP builds `openblas_get_num_threads` returns the compiled-in maximum (16) before the first call, and afterwards whatever the last caller on any thread used: it is not a per-thread getter.
- BLIS writes a global and the caller's thread-local copy; a thread copies the global on its first BLIS call and never looks again.
- `libflame`'s setter writes the thread-local count but not the "initialised" flag, so the thread's first `fla_thread_get_num_threads` overwrites it with the global: a cold `set(5)` ran 8 even with no getter in the probe. `libflame`'s LU runs its own region only at a count of 4 or more. On a warm thread, both setters at 2, 3 and 5 ran 2, 3 and 5; `libflame`'s alone ran 8, 8 and 5; BLIS's alone ran 8 at every count.
- `omp_set_num_threads` writes only the calling thread's ICV; a thread the runtime has not seen starts from the global default. This is the OpenMP specification's scoping rule.
- scipy-openblas exports `openblas_set_num_threads_local` without its `scipy_` prefix.

### When the environment is read

| Family | Variable | Read |
|---|---|---|
| OpenBLAS pthreads | `OPENBLAS_NUM_THREADS`, `GOTO_NUM_THREADS`, `OMP_NUM_THREADS` | at library load |
| OpenBLAS OpenMP | `OPENBLAS_NUM_THREADS` | **never** |
| OpenBLAS OpenMP, `libgomp` | `OMP_NUM_THREADS` | at library load |
| LLVM `libomp`, AOCL `libomp`, `libiomp5` | `OMP_NUM_THREADS` | at the first call into the runtime |
| MKL INTEL and GNU | `MKL_NUM_THREADS` | at the first MKL call (`OMP_NUM_THREADS` as the runtime under it) |
| AOCL BLIS, `libflame` | `BLIS_NUM_THREADS`, `FLA_NUM_THREADS`, `OMP_NUM_THREADS` | at the first BLIS or `libflame` call |

No family rereads the environment after its first call.

### Calls from inside a Consumer's parallel region of 4 threads

| Provider | Runtime vs the Consumer's | Busy, nothing set | Busy after a process-wide `set(2)` on main |
|---|---|---|---|
| OpenBLAS pthreads | own pool | 11; the 4 calls run one after another | 5, still one after another |
| OpenBLAS OpenMP 0.3.33 | same | 4 | 4 |
| OpenBLAS OpenMP 0.3.34 | same | 4 | **never returns** (also at `set(8)`) |
| plain OpenMP provider | same | 4 | 4 |
| plain OpenMP provider on an LLVM-family runtime | different (Consumer on `libgomp`) | **32** | 26 |
| MKL, layer opened on first call | same | 4 | 4 |
| MKL GNU on `libgomp`, Consumer on `libomp` | different | **32** | 8 |
| AOCL BLIS | different (Consumer on `libgomp`) | **32** | 8 |
| AOCL `libflame` | different (Consumer on `libgomp`) | **32** | 32 (the cold set was dropped) |

On a shared runtime every provider drops to one thread per caller. On a different runtime the provider cannot see the region and P × N threads run. On OpenBLAS OpenMP 0.3.34, after `openblas_set_num_threads` with a count above 1, a `dgemm` from inside the region never returns, on `libgomp` and on LLVM `libomp`: one thread spins and three sleep.

| Process | Provider's regions served by | `omp_set_num_threads` through the provider handle reaches |
|---|---|---|
| No Consumer runtime | its own `DT_NEEDED` runtime | the serving runtime |
| Consumer on `libgomp`; AOCL or another Clang-built provider | its own `libomp` (`libgomp` has no `__kmpc_*`) | the serving runtime |
| Consumer on LLVM `libomp`; any GCC-built provider | **`libomp`**, which exports `GOMP_*`; `libgomp` mapped but idle | **`libgomp`, the wrong runtime**: a GCC-built plain provider's `set(2)` left 8 threads |
| Consumer on `libgomp`; `libmkl_rt` with `MKL_THREADING_LAYER=INTEL` | **`libgomp`**: `libmkl_rt` opened its GNU layer and never mapped `libiomp5` | n/a, MKL has its own setter |

### `fork()`

| Family | Child after a warm parent |
|---|---|
| OpenBLAS pthreads | works, count kept; passes under TSan |
| OpenBLAS OpenMP on `libgomp`; `libgomp` alone; MKL GNU | **hangs** |
| OpenBLAS OpenMP 0.3.34 on LLVM `libomp` | **SIGSEGV** |
| LLVM `libomp`, AOCL `libomp`, `libiomp5` alone | works, count **reset to 8** |
| MKL INTEL; AOCL BLIS | works, count kept |
| MKL TBB | works on 1 thread, getter still says 8 |
| Any family, fork before the first threaded call | works |

Under `tcmalloc` every outcome is the same. Under TSan the child dies for `libomp` and MKL INTEL ("starting new threads after multi-threaded fork is not supported").

### Pthreads or OpenMP baseline

| | pthreads build | OpenMP build |
|---|---|---|
| Setter scope | process-wide, one call | calling thread (or the 0.3.34 setter and its hang) |
| Extra runtime dependency | none | an OpenMP runtime, whichever the Consumer loaded first |
| Inside a Consumer region | no oversubscription; calls queue on one pool | one thread per caller on a shared runtime |
| `fork()` after use | works, count kept | hangs on `libgomp`, SIGSEGV on `libomp` (0.3.34) |
| Threads created | one pool: 9 to 11 tasks with 2 to 4 calling threads | one team per calling thread: 16 and 24 tasks with 2 and 3 calling threads |

## Conclusion

No family split lets BLASius forward one call and call the result process-wide. A `set` is process-wide for OpenBLAS pthreads, MKL on its OpenMP layers and OpenMP OpenBLAS 0.3.34 (with its hang); process-wide only for threads not yet seen for AOCL BLIS; calling-thread-only for `omp_set_num_threads` on every runtime, `MKL_Set_Num_Threads_Local`, `bli_thread_set_num_threads_local` and `libflame`; and without effect for OpenMP OpenBLAS up to 0.3.33, MKL TBB and MKL SEQUENTIAL. Every working setter takes a count. So the endpoint can hold one process-wide requested count, but BLASius has to deliver it: re-apply it on each calling thread for the per-thread families, by comparing a thread-local generation with a process-wide one bumped on every set, every Swap publish and in a `fork()` child handler. For OpenMP providers the setter must be the serving runtime's `omp_set_num_threads`, looked up in global scope first and in the provider handle second, the order the dynamic linker used; never `openblas_set_num_threads` on an OpenMP OpenBLAS. AOCL needs `bli_thread_set_num_threads` for new threads plus, per thread, `bli_thread_set_num_threads_local` and `fla_thread_get_num_threads` before `fla_thread_set_num_threads`. The getter should return BLASius's own count, because provider getters are per thread, stale or meaningless across threads. BLASius cannot steer a loaded provider through the environment, and cannot make a child process work when `libgomp` serves the provider. The measurements favour a pthreads Shipped baseline.

## Limits

- **Not run:** ArmPL `_mp` (no x86_64 build; the bare-runtime rows stand in for it); Accelerate, whose on/off, per-thread `BLASSetThreading` comes from [macOS arm64 smoke test of provider assumptions](macos-arm64-smoke.md); aarch64 and macOS.
- **Not measured:** the hot-path cost of the per-thread generation check, or of saving and restoring the OpenMP ICV around each call.
- **Reasoned, not run:** that `omp_set_num_threads` from BLASius also shrinks the Consumer's own later regions on that thread when they share a runtime (the same ICV). The AOCL get-then-set order was read from source and is consistent with the warm-thread runs, but was not run as its own case; MKL TBB was not run beyond the calling thread.
- **Why OpenMP OpenBLAS 0.3.34 hangs** is unknown; no backtrace could be taken, and it was not reported upstream.
- Two LLVM-family runtimes in one process were left out (see [AOCL and the LLVM `libomp` thread-exit crash](aocl-libomp-crash.md)). Helper threads stayed alive and the probe left through `_exit`, which avoids that crash.
- The `fork()` SIGSEGV row is conda-forge's 0.3.34 binary pointed at LLVM `libomp` 23.1.1, which reproduces conda-forge's layout, not its exact `libomp` version. The MKL `_local` row rests on the measurement; Intel's page for it was seen only as a search-engine summary.

## Used by

- [Architecture](../ARCHITECTURE.md), the thread-control section (§6.5): the per-family table and the per-thread re-apply hook
- [Usage: thread control](../CONFIGURATION.md#thread-control)
- [Development guide: Shipped baseline build flags](../DEVELOPMENT.md#shipped-baseline-build-flags), for pthreads as the default threading
