<!-- SPDX-License-Identifier: Apache-2.0 -->
# AOCL and the LLVM `libomp` thread-exit crash

## Question

AMD's AOCL binaries, loaded beside an OpenBLAS and called from 8 caller threads that rotate across the two providers, crashed in 2 to 4 of 5 runs with a segfault in `___kmp_fast_free` inside AOCL's bundled LLVM `libomp`. Is the cause two OpenMP runtimes in one process, the rotation between providers, provider isolation, or something else? What triggers it, which runtimes have it, and what avoids it?

## System

- Linux x86_64, AMD Zen 3, 8 physical cores. glibc 2.44, GCC 16.2.1, Clang 23.1.1, valgrind 3.25.1. Every run pinned to cores 0–7 with `OMP_NUM_THREADS=4`.
- Providers: AOCL 5.3 LP64 (`libflame` and `libblis-mt` from AMD's `aoclda` 5.3 wheel, built with AOCC 5.2.0, which reports clang 17.0.6, and bundling its own `libomp`); system OpenBLAS 0.3.34 (OpenMP build, on `libgomp`); scipy-openblas32 (pthreads build, bundled in the SciPy 1.18.0 wheel); MKL 2026.1 `libmkl_rt` on its GNU and INTEL threading layers; conda-forge's GCC 14.3 build of AOCL 5.2 (on `libgomp`) as a stand-in for a GCC-built AOCL.
- OpenMP runtimes: AOCL's bundled `libomp`; LLVM `libomp` 23.1.1; Intel `libiomp5` 5.0.20260213 (MKL's INTEL-layer runtime); `libgomp` 16.2.1. Allocators: glibc and gperftools `tcmalloc`.

## Method

The harness is the one described in [Provider symbol isolation in one process](provider-isolation.md): providers opened `RTLD_NOW | RTLD_LOCAL` with no rebinding, then `cblas_dgemm`, `LAPACKE_dgeqrf`, `LAPACKE_dgesv`, `LAPACKE_dsyev`, `LAPACKE_dgesdd` and `LAPACKE_zheev` run at n = 200 and checked against independent residuals. The failing command used 8 caller threads, each running 4 iterations of the workload and rotating across two provider slots. Four controls were added:

- **Hold:** no caller thread exits until every caller has finished.
- **Churn K:** each of the 8 caller slots runs K short-lived caller threads one after another, one iteration each.
- **Only:** run a subset of the routines.
- **Non-provider slots:** a slot that sleeps, or burns one core, for a given number of milliseconds instead of calling a library.

Each row ran 10 times (4 for the MKL rows), as separate processes. A crash or abort counted as a result. Each run recorded the OpenMP runtimes mapped (`dl_iterate_phdr`) after loading, at exit and in a crash handler, and `LD_DEBUG=bindings` showed which runtime each provider's `__kmpc_fork_call` or `GOMP_parallel` bound to. A runtime was substituted either by a symlink under the file name AOCL asks for, or by `LD_PRELOAD`.

**Minimal reproducer, no BLAS.** A C program starts short-lived pthreads in waves. Each thread opens one `#pragma omp parallel num_threads(4)` region whose primary thread creates 200 explicit tasks (each a short floating-point loop) inside `single`, then exits. Shape W is 20 waves of 8 threads; shape S is 160 waves of 1 thread, so one caller is alive at a time. A hold variant parks every thread on a barrier until the end. It was built with Clang against each LLVM-family runtime and with GCC against `libgomp`, and run under memcheck, ASan and TSan.

Further probes: gdb breakpoints on `libomp`'s task-allocation and teams entry points to find where AOCL enters tasking; a search of AOCL's BSD-3-Clause sources, `amd/libflame` and `amd/blis` at tag `5.3.2`, for functions that contain `#pragma omp task`, `taskgroup` or `taskloop`, or that call `GOMP_task`, `GOMP_taskloop` or a `__kmpc_*` task entry point, counting only directories the build includes; and the `libomp` sources at `llvmorg-17.0.6` (the base of AOCL's runtime) and LLVM `main`.

## Results

### The trigger is a caller thread that exits

| Case (AOCL `libomp` serving AOCL) | Pass of 10 |
|---|---|
| AOCL + system OpenBLAS, rotating | 3 |
| AOCL + scipy-openblas32, rotating (AOCL's `libomp` the only runtime mapped) | 4 |
| AOCL + a slot that burns a core for 50 ms | 4 |
| AOCL + a slot that sleeps 50 ms | 9 |
| AOCL alone, 4 iterations per caller | 10 |
| Any of the three rotating mixes, with hold | 10 |
| AOCL alone, churn 4 | **0** |
| AOCL alone, churn 4, `dsyev` only | 1 |
| AOCL alone, churn 4, every routine except `dsyev` | 10 |
| System OpenBLAS alone, churn 4 | 10 |

- A second OpenMP runtime is not needed: three crashing rows have AOCL's `libomp` as the only runtime. The rotation only made callers whose last iteration landed elsewhere exit while others were still inside AOCL.
- Every crash is in `___kmp_fast_free`, on a worker thread inside `__kmpc_barrier`.
- `LAPACKE_dsyev` is the only routine in the workload that creates tasks: `aocl_lapack_dsyev` → `dsytrd_fla_parallel` → `__kmpc_omp_task_alloc`.

### Mechanism

1. The caller's `dsyev` runs a `parallel` / `single` / `taskgroup` / `task` region, and allocates each task from its own per-thread 1 MiB pool (`___kmp_fast_allocate` → `bget`).
2. A worker that finishes another thread's task parks the block on its own `th_free_list_other` list and returns it to the owner later, in batches. Until then it holds pointers into the caller's pool.
3. When the caller exits, `libomp`'s thread-key destructor reaches `__kmp_reap_thread`, which calls `__kmp_free_fast_memory`. That frees every pool block that has a free buffer at its start, without checking the rest of the block, then frees the thread structure.
4. The worker joins another team. On its next foreign free, `___kmp_fast_free` reads the parked block's header from freed memory and writes into the dead owner's `th_free_list_sync`.

memcheck shows the invalid read and invalid writes inside a freed 1,048,576-byte block allocated by `bget` from `__kmpc_omp_task_alloc` and freed by `__kmp_free_fast_memory` under `__kmp_reap_thread`, plus reads of the freed thread structure. The program then prints `PASS`: memcheck keeps freed memory readable. The fast allocator and the reap path are textually identical on LLVM `main`. This is the defect reported as [llvm/llvm-project#42708](https://github.com/llvm/llvm-project/issues/42708) (filed in 2019 against `libomp` 8 and 9, open, with no diagnosis), whose stacks match frame for frame.

### Which runtimes have it

| Minimal reproducer | W pass | S pass |
|---|---|---|
| Clang, LLVM `libomp` 23.1.1 | 8 | **0** |
| Clang, AOCL's `libomp` | 8 | **0** |
| Either LLVM `libomp`, callers held, or `KMP_TASKING=0` | 10 | 10 |
| Clang, Intel `libiomp5` | 10 | 10 |
| GCC, `libgomp` | 10 | 10 |
| GCC, LLVM `libomp` 23.1.1 or AOCL's `libomp` preloaded (serving `GOMP_*`) | 9 / 5 | **0** |
| LLVM `libomp` 23.1.1, `tcmalloc` preloaded, or `MALLOC_PERTURB_=165` | not run | **0** |
| Clang ASan, `libomp` uninstrumented | not run | 10, no report |
| Clang TSan, `libomp` uninstrumented | not run | **0** |

W is timing-dependent (an earlier run gave 6, 6, 5 and 7); S is not. ASan hides the defect, probably because its quarantine keeps the freed pool mapped; that reason was not verified.

### Runtime substitution with AOCL

| AOCL served by | Pass, rotating with OpenBLAS | Pass, AOCL alone, churn 4 |
|---|---|---|
| AOCL's `libomp` | 3 | 0 |
| LLVM `libomp` 23.1.1 (symlink) | 3 | 0 |
| LLVM `libomp` 23.1.1 preloaded (also serving OpenBLAS's `GOMP_*`) | 2 | not run |
| `libgomp` preloaded | 1 (AOCL still on its own `libomp`: `libgomp` has no `__kmpc_*`) | not run |
| Intel `libiomp5` (symlink) | **10** | **10** |
| GCC-built AOCL 5.2 on `libgomp` | 10, and 10 rotating with scipy-openblas32 | 10, also with `tcmalloc` |
| GCC-built AOCL 5.2 with LLVM `libomp` 23.1.1 preloaded | not run | **0** |

### Settings and allocators

| Setting, AOCL's `libomp` | Rotating (3 of 10 without it) | Churn 4 (0 of 10 without it) |
|---|---|---|
| `KMP_TASKING=0` (tasks run in the creating thread) | 10 | 10 |
| `OMP_NUM_THREADS=1` | 10 | 10 |
| `KMP_BLOCKTIME=0`, or `OMP_WAIT_POLICY=passive` | not run | 0 |
| `tcmalloc` preloaded | **10**, with verified results | 0, now also faulting in `___kmp_fast_allocate` and `brel` |

glibc unmaps the freed 1 MiB block, so the stale access faults at once. `tcmalloc` keeps the memory mapped and reuses it, so a run can pass while `libomp` writes into memory that may already belong to someone else.

### AOCL with MKL

| Load order, MKL layer | Global scope serves | Pass of 4, callers held |
|---|---|---|
| AOCL, then MKL GNU (and the reverse) | `GOMP_parallel` from `libgomp`; AOCL stays on its own `libomp` | 4 |
| AOCL, then MKL INTEL | both entry points from `libiomp5` | **0**: abort, `OMP: Error #15: Initializing libiomp5.so, but found libomp.so already initialized.` |
| The same with `KMP_DUPLICATE_LIB_OK=TRUE` | the same | 4 |
| MKL INTEL, then AOCL | `libiomp5`, which AOCL's `__kmpc_*` bind to; AOCL's `libomp` mapped but never started | 4 |

MKL primed after its own load opens its threading layer `RTLD_GLOBAL`, so the layer's runtime lands in global scope. Two LLVM-family runtimes (LLVM `libomp` and Intel `libiomp5`) cannot both start: the second one's duplicate-library check aborts the process inside the provider's first threaded call.

### Task creators in the AOCL 5.3.2 sources

`libflame`: `dsytrd_fla_parallel` (under `dsyev` and the other double-precision symmetric eigensolvers that call `dsytrd`), the two-stage `{s,d}sytrd_sb2st` and `{c,z}hetrd_hb2st`, and a tiled `omp_dpotrf` family. All of them are compiled only with `FLA_OPENMP_MULTITHREADING`. AOCL-BLAS (`amd/blis`) creates no tasks. The legacy `openflame` variants under `libflame`'s `src/blas/3` use Intel's old `#pragma intel omp task` extension and are not in the build.

## Conclusion

The crash is a use-after-free in LLVM's OpenMP runtime, not a two-runtime, rotation or isolation problem. It needs three things at once: a provider served by LLVM `libomp`, a routine that creates explicit OpenMP tasks, and a calling thread that exits while other threads keep calling such routines. AMD's AOCL binaries meet the first two through `dsyev` and the other task-using eigensolvers, with or without BLASius. No LLVM `libomp` avoids it, and preloading one to unify runtimes moves GNU-ABI callers onto the defective runtime. What avoids it: caller threads that stay alive, `KMP_TASKING=0` or `OMP_NUM_THREADS=1`, a GCC-built AOCL on `libgomp`, or AMD's binaries served by Intel's `libiomp5`. A different hazard came out of the MKL rows: two LLVM-family runtimes cannot both start in one process, so AOCL followed by MKL's INTEL layer aborts, while the reverse order silently runs AOCL on `libiomp5`. For BLASius this means: never call a provider from a BLASius-owned thread that then exits, don't preload LLVM `libomp`, look up `omp_*` thread control in the order the linker bound the provider (global scope first), and keep caller threads alive in Swap tests so they don't report this defect as a Swap failure.

## Limits

- **Why Intel's `libiomp5` is unaffected** was not investigated, nor whether older `libiomp5` releases are.
- **Read from source, not run:** that LLVM `main` still has the defect (the newest runtime run is 23.1.1). The task-creator list also comes from source, from the 5.3.2 tag rather than AMD's 5.3 binaries that were run, and of those routines only `dsyev` was run.
- The "MKL INTEL, then AOCL" pass ran without rebinding: AOCL's `__kmpc_*` bound to the `libiomp5` already in global scope, and AOCL's `libomp` never started. The prototype harness of [Targeted rebinding gates](rebinding-gates.md) saw this order abort with `OMP: Error #15`; `libblasius`, which leaves OpenMP symbols out of rebinding, accepts it, and AOCL runs correctly on `libiomp5` (MKL 2026.1, AOCL 5.3, x86_64).
- **Not run:** AOCL built from source, AOCL ILP64 (the `aoclda` wheel is LP64 only), jemalloc and mimalloc, ASan and TSan builds of the harness with AOCL (the minimal reproducer ran under both instead), ArmPL, aarch64 and macOS.
- **Not measured:** the cost of `KMP_TASKING=0` on `dsyev`, and oversubscription with two runtimes.
- Whether MKL creates explicit tasks was not checked, so MKL on its INTEL layer is not shown to be exposed, only not shown to fail.
- A Consumer built with `clang -fopenmp` next to AOCL's bundled `libomp` should hit the same duplicate-runtime abort; not run.
- No fix was written, and nothing was reported upstream.

## Used by

- [ADR 0001: targeted rebinding for provider isolation](../adr/0001-targeted-rebinding-for-provider-isolation.md), for keeping OpenMP runtimes out of the rebinding set and the two-runtime-family hazard
- [Usage: thread control](../CONFIGURATION.md#thread-control), for the OpenMP-runtime rules
- [Thread-control scope per provider family](thread-control-scope.md)
