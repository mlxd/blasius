# GPU and sparse surface design

The sparse Surface is implemented. The GPU surface is a design only: no GPU code exists, and
[§4](#4-what-the-gpu-surface-needs-first) lists what it needs first. This page is for contributors. It
says why neither can reuse the CBLAS dispatch path, and what shape each takes. To call the sparse
operations, read [SPARSE.md](SPARSE.md).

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
an adapter, not a rename. For dense BLAS that adapter can mostly be generated, because the
differences follow one pattern for nearly every routine; LAPACK routines differ one by one.

Any "transparent" bridge must implicitly allocate device
buffers, copy in, launch and copy out, on every call. For L1/L2 that transfer cost usually
exceeds the compute; pretending it is a drop-in BLAS would be a performance trap.
(NVIDIA's own drop-in, NVBLAS, intercepts only L3 routines for exactly this reason,
and it interposes the *Fortran* symbols, not CBLAS.)

## 2. Proposed design: a separate device surface

Keep it apart from the CPU tables rather than widening them:

1. **Keep the CBLAS/LAPACKE surface CPU-only.** No implicit host↔device staging,
   ever. A CBLAS call means the same thing whichever provider serves it.
2. **The caller owns the stream.** A context object borrows it, so BLASius never decides
   when device work is ordered or waited for. Programs that use a GPU already have a stream.
3. **Explicit device API** (`blasius_gpu.h`, a C ABI like the rest of BLASius): the caller
   passes device pointers and a context. Column-major is the native layout. A row-major
   request can be served by swapping the transpose and triangle flags for every Level 3
   routine. That is not enough for some complex Level 2 routines, which also need a
   conjugated operand, so those would report "unsupported" rather than copy silently.
4. **Loading reuses `DLMgr` and its verbatim symbol lookup.** `libcublas.so` symbols are
   unmangled; the existing loader, which already looks up MKL and OpenMP thread-control
   names that way, suffices for cuBLAS. cuSOLVER and cuSPARSE also need a check that the
   loaded libraries belong to one CUDA release.
5. **NVBLAS stays outside BLASius.** It interposes Fortran L3 symbols, so preloading it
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

## 4. What the GPU surface needs first

1. **Input from GPU-using Consumers.** The device API would be a public commitment: who owns
   the context, stream and workspace, and how device pointers are passed. Those choices have
   to fit the programs that would call it.
2. **Real GPU hardware to test on.** A fake runtime in host memory can test the context,
   enum translation and Swap logic. Numerical results, asynchronous execution and the vendor
   runtimes themselves need CUDA and ROCm devices.

GPU is an additive surface: the CPU Surfaces neither depend on it nor change when it arrives.

## 5. Considered options

| Option | Outcome | Reason |
|------|----------|--------|
| GPU behind the CBLAS surface | Rejected | The ABIs differ structurally (§1), and a bridge would have to copy host data to the device and back on every call, which usually costs more than an L1 or L2 operation itself |
| A separate device surface | Proposed (§2) | Device pointers and the context stay explicit, so no transfer is hidden. It needs §4 first |
| An NVBLAS preset | Rejected | NVBLAS intercepts Fortran L3 symbols, not CBLAS, so it is not a provider BLASius can load and mangle; a user can still preload it for code that calls the Fortran names (§2) |
| Sparse through Symbol mangling | Rejected | Mangling renames functions that share an ABI. The vendors' sparse interfaces share none (§3) |
| Sparse through a BLASius-owned interface and Adapters | Implemented (§3) | One interface with a real error channel, a built-in reference provider that takes every matrix, and vendor code behind an Adapter |
