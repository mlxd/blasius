<!-- SPDX-License-Identifier: Apache-2.0 -->
# GPU library

`libblasius_gpu` calls NVIDIA's cuBLAS on data that is already on the GPU. You choose the cuBLAS at
run time, so one build of your program works with several CUDA releases, and needs no CUDA toolkit to
build.

- **It needs an NVIDIA GPU** on Linux, with its driver and a cuBLAS. BLASius doesn't bring one.
- **AMD and Intel GPUs are not supported yet.**
- **Routines:** `gemm`, `trsm` and `gemv`, in single and double precision, real and complex (`s`, `d`,
  `c` and `z`).
- **It is experimental:** it may change in any 0.x minor release.

It is a library of its own, off by default. `libblasius` and the Python package don't contain it, and
nothing in BLASius sends a CBLAS call to a GPU
([why](GPU_SPARSE.md#1-why-gpu-providers-dont-slot-into-the-existing-dispatch)).

## Build it

Turn it on when you build BLASius:

```sh
cmake -B build -DBLASIUS_GPU=ON
cmake --build build
cmake --install build --prefix <prefix>
```

Then link it. It doesn't need `libblasius`, and works beside it:

```cmake
find_package(BLASius REQUIRED)
target_link_libraries(app PRIVATE BLASius::gpu)
```

## A first example

```c
#include <blasius/blasius_gpu.h>

/* a, b and c are n x n matrices of double in device memory; stream is your cudaStream_t. */
blasius_gpu_context* ctx = NULL;
if (blasius_gpu_set_provider("libcublas.so.13") != BLASIUS_STATUS_OK) { /* no such cuBLAS */ }
if (blasius_gpu_context_create(&ctx, stream) != BLASIUS_STATUS_OK) { /* no usable GPU */ }

/* c = a * b, column-major (102), neither transposed (111). Flags have the CBLAS values. */
blasius_gpu_dgemm(ctx, 102, 111, 111, n, n, n, 1.0, a, n, b, n, 0.0, c, n);

cudaStreamSynchronize(stream);      /* the result is there now, not before */
blasius_gpu_context_destroy(ctx);   /* may wait for the device; the stream stays yours */
```

The [C API reference](api/c.md#gpu-library) has every function.

## Choose the cuBLAS

`blasius_gpu_set_provider` takes a path, or a name that the loader searches for:

| Where cuBLAS is | What to pass |
|---|---|
| A CUDA toolkit on the loader's path | `"libcublas.so.13"` |
| A CUDA toolkit elsewhere | `"/opt/cuda/lib64/libcublas.so.13"` |
| The `nvidia-cublas-cu12` wheel | `"<site-packages>/nvidia/cublas/lib/libcublas.so.12"` |

- **Nothing is searched for or opened** before you call it. Without it, creating a context returns
  `BLASIUS_STATUS_NO_PROVIDER`.
- **Call it again to change the library.** Contexts created from then on use the new one. The others
  keep theirs, and their work is not disturbed.
- **Tested with** cuBLAS 11.11, 12.1 and 13.11, all three in one process.
- The settings of `libblasius` (`BLASIUS_*` variables, `blasius.toml`) have no effect here.

## Rules for the caller

- **Stream.** It is yours, and must outlive the context. A context keeps its stream for life: create
  one per stream. `NULL` is the default stream.
- **CUDA context.** The one that is current when you create the BLASius context has to be current in
  every later call with it.
- **Memory.** Matrices and vectors are in device memory. `alpha` and `beta` are plain values.
- **Results.** A call returns when its work is queued. Synchronise the stream before you read the output.
- **Threads.** One context is used by one thread at a time. Several contexts can share a stream.

## When a call fails

Every call returns a `blasius_status`. `blasius_gpu_last_vendor_code()` has cuBLAS's own number for
the last call of the same thread, or 0.

| Status | Meaning |
|---|---|
| `BLASIUS_STATUS_BAD_VALUE` | An argument is wrong, or a size is beyond 32 bits and this cuBLAS (before version 12) can't take it |
| `BLASIUS_STATUS_UNSUPPORTED` | This cuBLAS lacks the routine, the GPU lacks a feature it needs, or the call is `gemv` with the conjugate transpose of a complex row-major matrix |
| `BLASIUS_STATUS_PROVIDER_FAILURE` | cuBLAS reported another error: look at its number |

- **Nothing falls back to the CPU.** That would copy your matrices to the host and wait for the device.
  Your program decides what to do instead.
- **Errors during execution** appear when you synchronise the stream, as with cuBLAS itself.
- cuBLAS also prints a line such as `On entry to DGEMM parameter number 8 had an illegal value`. For
  a row-major call the number counts the arguments of the column-major call that was made.

The decisions behind the interface are in
[ADR 0019](adr/0019-gpu-blas-is-a-separate-library-on-the-callers-stream.md).
