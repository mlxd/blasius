---
status: accepted
---

# GPU BLAS is a separate library that works on the caller's stream

GPU BLAS libraries don't have the CBLAS interface. Their arguments are in device memory, a call needs a handle and a stream, and it returns before the work is done. So they can't be providers of the dense Surface ([GPU_SPARSE.md](../GPU_SPARSE.md) has the comparison). BLASius serves them through a library of its own, `libblasius_gpu`, with a small C API, `blasius_gpu.h`. It is experimental: this record says what the API commits to, so that it can grow without changing shape.

## Decision

- **A library of its own.** `libblasius_gpu` is built with `BLASIUS_GPU`, which is off by default. It has its own SONAME, exports only `blasius_gpu_*`, and doesn't link `libblasius`. A program that doesn't use a GPU sees no difference: not in the exports, the size or the start-up of `libblasius`. The Python wheel doesn't contain it.
- **The rules of ADR 0005 hold.** A C ABI, an opaque handle, a status from every call, headers generated from C++. There is no C++ wrapper yet: over sixteen C functions it would add little, and it would be a second interface to keep stable.
- **A context is one provider and one stream, for life.** The stream is always the caller's. BLASius borrows it and never creates, waits for or destroys one, because every GPU program already has streams and orders its work by them. A null stream is the vendor's default stream. A context can't move to another stream: what a vendor's handle keeps for its stream makes that unsafe on some of them.
- **The device is the current one.** A context belongs to the GPU of the CUDA context that is current when it is created, as `cublasCreate` has it. There is no device argument that could contradict the stream.
- **Nothing moves between host and device.** Matrices and vectors are device pointers, and `alpha` and `beta` are plain values. A call never reads or writes matrix data on the host, and copies nothing behind the caller's back. A vendor routine that does so is left out.
- **A Gap returns a status.** This is an exception to ADR 0008. The Baseline provider runs on the CPU, so using it would mean copying the matrices to the host and waiting for the device, which is the cost a GPU program is written to avoid. The GPU Surface therefore has no Baseline provider and no Shipped baseline, and `on_missing` doesn't apply to it. The call returns `BLASIUS_STATUS_UNSUPPORTED` and leaves its output alone.
- **The program names the provider.** `blasius_gpu_set_provider` takes a path or a name for the loader, and nothing is opened before that. There is no Default search: opening cuBLAS maps hundreds of megabytes, and creating a handle takes device memory.
- **A Swap is for new contexts only.** It opens and checks the library, then publishes it, as in ADR 0009. An existing context keeps its provider, as a sparse matrix does. A Swap never destroys a context, because `cublasDestroy` waits for all the work on the device. A Swap stays within one Backend: a device pointer of one vendor means nothing to another, so a library without cuBLAS's names is refused.
- **Sizes are `int64_t`, in one function.** Sizes are passed by value, so one entry serves both index widths. The provider's 64-bit names are used where it has them (cuBLAS 12 and later). With 32-bit names only, a size that doesn't fit is `BLASIUS_STATUS_BAD_VALUE` and never cut. Routines whose *arrays* hold integers, such as pivots, will need both widths.
- **Row-major where flags are enough.** The libraries are column-major. `gemm` and `trsm` always have a column-major call that means the same, and so has `gemv`, except with the conjugate transpose of a complex row-major matrix: that is the conjugate alone, which has no flag. It is `BLASIUS_STATUS_UNSUPPORTED` rather than a hidden copy.
- **Vendor errors are translated and kept.** The status is BLASius's own. `blasius_gpu_last_vendor_code` has the vendor's number for the calling thread's last call. It is per thread, not per context, so that it also explains why a context could not be created. An error during execution appears where the program synchronises, as with the vendor's own calls.
- **BLASius states the vendor's ABI in its own words.** No CUDA header is needed to build, and no text is copied from one. cuBLAS itself is never shipped with BLASius: the program or its user installs it. One template per routine gives the signature for each datatype and width. A test compares them with the vendor's header where that is installed.
- **NVIDIA first.** AMD and Intel GPUs are not supported yet. AMD is to follow through rocBLAS once there is hardware to test on: a stand-in can't show that the real library works.

## Considered options

- **Behind the CBLAS names.** Every call would copy its data to the device and back, which usually costs more than a Level 1 or Level 2 operation.
- **Inside `libblasius`.** CPU users would carry it, and an experimental interface would share the SONAME of a stable one.
- **BLASius owns the stream.** Shorter to call, but the program could not order the work with its own kernels.
- **Taking the program's own vendor handle.** Useful to a program that has set a workspace on it. It can be added beside the stream when one asks.
- **A hidden context per thread, with CBLAS-like names.** Global state, and unclear with several GPUs.
- **Falling back to the CPU for a Gap.** A hidden transfer, as above. Falling back to another vendor's GPU is impossible.
- **Moving live contexts in a Swap.** It would have to wait for the device, and a program holds contexts BLASius can't replace.

## Consequences

- A program that must run on every machine keeps its own CPU path, and chooses it when a context can't be created.
- Several versions of cuBLAS can serve one process, on one stream. A cuBLAS that was used stays loaded.
- Portable code checks each status: a routine that one cuBLAS has may be a Gap in another.
- The provider is not a field of the configuration, so `blasius.toml` and the `BLASIUS_*` variables don't reach it.
