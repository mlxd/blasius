# GPU and sparse surface design

Neither GPU nor sparse routines can reuse the CBLAS dispatch path. This page is for contributors. It
says why, and what shape each takes instead. The sparse Surface is part of `libblasius`: to call it,
read [SPARSE.md](SPARSE.md). The GPU Surface is a library of its own, opt-in and experimental, with three
routines for NVIDIA GPUs: to call it, read [GPU.md](GPU.md). AMD and Intel GPUs are not supported yet.

## 1. Why GPU providers don't slot into the existing dispatch

The dense dispatch machinery rests on one assumption: a provider exports functions
that are **symbol-renamed but ABI-identical** to `cblas.h` / `lapacke.h`. GPU BLAS
libraries break that assumption in several ways:

| Property | CBLAS contract | cuBLAS / rocBLAS reality |
|----------|----------------|--------------------------|
| Memory | host pointers | **device** pointers (`cudaMalloc`'d); host data must be staged |
| Context | none: free functions | explicit handle (`cublasHandle_t` / `rocblas_handle`) passed to every call; it refers to a stream the caller owns |
| Completion | the call returns when the work is done | the call usually returns once the work is queued on the stream |
| Scalars and results | by value, or returned | through pointers, to host or device memory according to a mode set on the handle |
| Layout | row- or col-major selectable per call | column-major only (`cublasDgemm` has no order parameter) |
| Errors | none (xerbla aborts) | status codes per call (`CUBLAS_STATUS_*`) |
| Enum values | fixed by `cblas.h` | rocBLAS uses the CBLAS values, cuBLAS its own |
| Naming | `cblas_dgemm` | `cublasDgemm_v2`, with a separate `_64` form for 64-bit indices: different arity, not manglable |

So `mangleSymbol("cblas_dgemm", cfg)` can never reach `cublasDgemm_v2`: the gap is
an adapter, not a rename. For dense BLAS the differences follow one pattern, so the adapter
is mechanical: of the 142 CBLAS routines, 134 have a cuBLAS counterpart with a handle in front, no
layout, and scalars and results by address. `trmm` also takes a separate output matrix, two routines
need code of their own, and cuBLAS lacks two. LAPACK routines differ one by one.

Any "transparent" bridge must implicitly allocate device
buffers, copy in, launch and copy out, on every call. For L1/L2 that transfer cost usually
exceeds the compute; pretending it is a drop-in BLAS would be a performance trap.
(NVIDIA's own drop-in, NVBLAS, intercepts only L3 routines for exactly this reason,
and it interposes the *Fortran* symbols, not CBLAS.)

## 2. The design: a separate device surface

It is kept apart from the CPU tables rather than widening them
([ADR 0019](adr/0019-gpu-blas-is-a-separate-library-on-the-callers-stream.md) has every decision):

1. **Keep the CBLAS/LAPACKE surface CPU-only.** No implicit host↔device staging,
   ever. A CBLAS call means the same thing whichever provider serves it.
2. **The caller owns the stream.** A context object borrows it, so BLASius never decides
   when device work is ordered or waited for. Programs that use a GPU already have a stream.
   The vendor's handle is the context's own, and refers to that stream. It doesn't own it either.
3. **Explicit device API** (`blasius_gpu.h`, a C ABI like the rest of BLASius): the caller
   passes device pointers and a context. Column-major is the native layout. A row-major
   request can be served by swapping operands and flags for every Level 3 routine. That is not
   enough for 32 complex Level 2 routines, which also need a conjugated operand, so those
   report "unsupported" rather than copy silently.
4. **The provider is data, not a type.** It is chosen at run time and one library has both index
   widths, so no class or template parameter stands for a provider or a kind of device.
5. **Names are looked up verbatim.** `libcublas.so` symbols are unmangled, and carry their own
   version, so two releases can share a process. cuSOLVER would also need a check that the libraries
   it loads belong to one CUDA release: CUDA 12 and 13 have different cuSPARSE files under one SONAME.
6. **NVBLAS stays outside BLASius.** It interposes Fortran L3 symbols, so preloading it
   serves code that calls those names directly. It does not reach dispatched calls:
   the Fortran names libblasius exports are prefixed (ADR 0014), and on Linux rebinding keeps a
   provider's internal references inside the provider (ADR 0001). That follows from the
   two rules; it has not been run.

## 3. Why BLASius owns the sparse interface

There is no sparse C API that spans CPU and GPU vendors to dispatch over. The vendor
interfaces differ structurally, not just in naming:

- **MKL sparse**: `mkl_sparse_?_create_csr`, an inspector–executor model over an opaque
  `sparse_matrix_t`.
- **AOCL-Sparse**: `aoclsparse_create_?csr`, with hints as in MKL but a separate matrix
  descriptor, and one index width per library.
- **cuSPARSE**: a generic API, `cusparseCreateCsr` and `cusparseSpMV`, with explicit
  buffer-size negotiation and device memory.
- **Apple Accelerate**: its own `SparseMatrix_Double` structures, macOS only.

Symbol mangling has nothing to work on here: no reference header plays the part that
`cblas.h` and `lapacke.h` play for dense. So BLASius defines the interface itself, a small
C API ([ADR 0015](adr/0015-sparse-interface-descriptor-create-and-typed-operations.md)), and maps it onto each vendor library through an Adapter. Because the
interface is BLASius's own, every operation returns a status, which dense CBLAS cannot do.

How to call it, choose a provider and Swap is in
[SPARSE.md](SPARSE.md). How it is built, with its Slots, Adapters and
per-matrix fallback, is in [Sparse Surface](internals/sparse.md).

## 4. What the GPU surface needs to grow

1. **Programs that use it.** The library is small on purpose. More routines follow when a program
   replaces code of its own with them ([ROADMAP.md](ROADMAP.md#gpu-library)).
2. **Hardware for each vendor.** A stand-in in host memory tests the context, enum translation and
   Swap logic, with no GPU. Numerical results, asynchronous execution and the vendor's library need a
   real device. The NVIDIA part is tested on one. AMD support waits for an AMD GPU to test on.

GPU is an additive surface: the CPU Surfaces neither depend on it nor change with it.

## 5. Considered options

| Option | Outcome | Reason |
|------|----------|--------|
| GPU behind the CBLAS surface | Rejected | The ABIs differ structurally (§1), and a bridge would have to copy host data to the device and back on every call, which usually costs more than an L1 or L2 operation itself |
| A separate device surface | Implemented for three routines (§2) | Device pointers and the context stay explicit, so no transfer is hidden |
| An NVBLAS preset | Rejected | NVBLAS intercepts Fortran L3 symbols, not CBLAS, so it is not a provider BLASius can load and mangle; a user can still preload it for code that calls the Fortran names (§2) |
| Sparse through Symbol mangling | Rejected | Mangling renames functions that share an ABI. The vendors' sparse interfaces share none (§3) |
| Sparse through a BLASius-owned interface and Adapters | Implemented (§3) | One interface with a real error channel, a built-in reference provider that takes every matrix, and vendor code behind an Adapter |
