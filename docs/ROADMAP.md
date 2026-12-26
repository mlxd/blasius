<!-- SPDX-License-Identifier: Apache-2.0 -->
# Roadmap

Work that is planned but not part of the current release. None of these items is
scheduled, and each needs its own design pass before it is built. What the current release can't do
is in [FAILURES.md](FAILURES.md#known-limitations), and for macOS in [ADOPTING.md](ADOPTING.md#10-macos).

## Fortran names

The Fortran BLAS and LAPACK routines have entry points, prefixed in `libblasius` and plain in two
opt-in archives ([API_FORTRAN.md](API_FORTRAN.md#calling-from-fortran), ADR 0014), and Fortran modules
([API_FORTRAN.md](API_FORTRAN.md#the-fortran-modules), ADR 0016). On Linux, the
[drop-in libraries](DROP_IN_SYSTEM.md) (ADR 0018) give the plain names to programs that can't be relinked.
Still to come:

- **The 28 LAPACK auxiliaries the Shipped baseline does not export** (`?laqz0` to `?laqz4`,
  `?larf1f`, `?larf1l`, `?roundup_lwork`). It contains them.
- **The drop-in libraries on macOS.** They are written for ELF.

## GPU library

`libblasius_gpu` serves `gemm`, `trsm` and `gemv` on NVIDIA GPUs, as an experimental opt-in
([GPU.md](GPU.md), ADR 0019). AMD and Intel GPUs are not supported yet. How far it goes depends on
the programs that use it. Possible next steps:

- the rest of dense BLAS, and batched `gemm` and `trsm`;
- a context over a cuBLAS handle that the program already has;
- AMD GPUs through rocBLAS, which needs AMD hardware to test on;
- some LAPACK solvers, whose interfaces differ between vendors and need an Adapter each.

## Sparse formats, operations and providers

The sparse surface serves CSR, CSC, COO and BSR matrices today: products with a vector or a dense
matrix, triangular solves, products and sums of two sparse matrices, and conversion, on the
reference provider, oneMKL and AOCL-Sparse. [ADR 0015](adr/0015-sparse-interface-descriptor-create-and-typed-operations.md)
shows how the rest fits the same interface. Planned:

- An Arm provider. Until then the reference provider serves aarch64.
- cuSPARSE and Accelerate sparse providers behind the existing Adapter interface.
  cuSPARSE also needs a sparse interface for device memory, beside the GPU library above.
