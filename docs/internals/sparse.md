# Sparse Surface

The experimental sparse Surface (`<blasius/blasius_sparse.h>`) has its own Slots, one
per index width, on the same prepare-then-publish Swap as dense dispatch ([ADR 0009](../adr/0009-swap-is-prepare-then-publish-over-immutable-symbol-tables.md)). A matrix
stays bound to the provider that was Active when it was created. If that provider declines the
matrix, it moves to the sparse Baseline provider, and then to the reference provider (plain
loops), which is always available and takes every matrix.

The matrix keeps the caller's arrays, never a vendor's handle, as the source of truth, which
is what makes three things possible ([ADR 0015](../adr/0015-sparse-interface-descriptor-create-and-typed-operations.md)):

- An operation for which the matrix's Adapter returns `Status::Unsupported` runs on the Baseline
  provider and then the reference provider, from the same arrays (`runOperation()` in
  `sparse_api.cpp`). A Baseline provider that keeps a handle gets one at the first such call.
- `blasius_sparse_values_changed` builds the handle again (`Adapter::valuesChanged()`). If the
  provider refuses, its Adapter is left with a null handle, answers `Unsupported`, and the
  Baseline provider serves the matrix.
- `blasius_sparse_optimize` (`Adapter::optimize()`) is the only thing that lets a provider make
  a private copy.

What is written above is the default. `SparseSlots::onMissing()` holds the resolved
`sparse.on_missing`, or `on_missing` while that is unset, and is read only where something is
missing, so an operation its provider serves pays nothing for it:

| Missing | Decided in | `abort` | `status` |
|---|---|---|---|
| an operation | `refuseGap()` | logs an Error, aborts | `BLASIUS_SPARSE_UNSUPPORTED`; logged once at Info |
| a matrix, at creation | `refuseDeclined()` | logs an Error, aborts | the same, and a null handle |
| the named provider | `active()` returns null, then `refuseWithoutProvider()` | logs an Error, aborts | the same, and a null handle |

The first use of either Slot reads the choice, and an Application override of either field reads it
again (`refreshOnMissing()`). The aborts are in `sparse_api.cpp`, outside every lock, so the Error
reaches the log sink first. `active()` publishes nothing for a named provider that can't be used:
the next create tries again, and a Swap fills the Slot. A provider that refuses a matrix again in
`blasius_sparse_values_changed` returns its status there, and the operations that follow are Gaps.

Each provider is an Adapter (`sparse_adapter.hpp`): it creates and destroys a per-matrix handle
and runs the products, the solves, the sums and the conversion to CSR over a common `MatrixView`, which has
the descriptor's format, attributes, base and widths. Values and scalars cross that interface as
`void*` of the matrix's datatype. `withValueType()` turns the datatype back into a C++ type, so
the providers are templates over it. A vendor Adapter declares the few types and constants it
needs, so building it needs no vendor headers.

## What each provider serves

| | reference | `mkl` | `aocl` |
|---|---|---|---|
| Formats | CSR, CSC, COO, BSR | CSR, CSC, COO, BSR | CSR, CSC, BSR |
| BSR blocks | any shape, both layouts | square, both layouts | square, by columns, in a general matrix |
| Sparse times sparse, sparse add | every pair | general matrices with entries: CSR and CSC in any pair, or two BSR matrices with the same blocks | general CSR and CSC matrices, in any pair |
| Index widths | all three | LP64 and ILP64, from one library | the width of the library |
| 64-bit offsets with 32-bit indices | yes | declined | declined |
| Repeated entries | summed | declined | declined |
| No entries at all | yes | COO declined | declined |

The Adapters decline, or leave to the Baseline provider, what these libraries (oneMKL 2026.1 and
AOCL-Sparse 5.3) lack or get wrong. The Gaps on a matrix that `mkl` took:

- `spmv`: complex `conj_trans` of a triangular CSC matrix.
- `trsv` and `trsm`: any matrix whose entries are not in ascending order.
- `spmm` and `trsm` in the refused layout: COO, and complex `conj_trans` of a general or triangular
  CSC matrix. With CSC and COO, oneMKL takes dense matrices only by rows when the indices are
  zero-based, and only by columns when they are one-based; the other layout is the refused one.
- `spmm`: one-based COO.
- `spmm` and `trsm` with BSR: complex `conj_trans` of a triangular matrix, and one dense column by
  rows with a leading dimension above 1. oneMKL reports the first as not supported after it has
  written to the output, and computes the second as if the leading dimension were 1. It also declines
  some combinations of layouts itself.
- Sparse products: complex `conj_trans` of a CSC operand. Sums: complex `conj_trans` of A when one
  matrix is CSC and the other CSR.

And on a matrix that `aocl` took:

- `spmv`: complex `conj_trans` of a general or triangular CSC matrix, and a double-precision unit
  upper triangle that the library would walk by rows.
- `spmm`: triangular matrices, and complex `conj_trans` of a general CSC matrix.
- Everything but `spmv` with `no_trans` for BSR, which includes conversion.
- Sparse products: complex `conj_trans` of a CSC operand. Sums: complex `conj_trans` of A when one
  matrix is CSC and the other CSR.

### CSC through the transposed view

The CSC arrays of a matrix are the CSR arrays of its transpose. `borrowed_arrays.hpp` has the one
mapping every Adapter uses: `transposedView()` swaps rows and columns and flips `fill`, without
touching an array, and `transposedOp()` gives the operation to ask for, or nothing where there is
no exact one:

| Matrix | `no_trans` | `trans` | `conj_trans` |
|---|---|---|---|
| real | `trans` | `no_trans` | `no_trans` |
| complex, general or triangular | `trans` | `no_trans` | none: a Gap |
| complex, symmetric | `trans` | `no_trans` | `conj_trans` |
| complex, Hermitian | `trans` | `no_trans` | `trans` |

An Adapter makes the provider's handle for the view at the first operation that needs it, beside
the handle for the matrix as it is, and drops both when the values change. The view serves:

- on `mkl`, `spmm` and `trsm` in the layout its CSC handle refuses, and every operation when a
  oneMKL has no CSC;
- on `aocl`, `spmm` of general, symmetric and Hermitian matrices, since AOCL-Sparse multiplies
  dense matrices with CSR only;
- on both, products and sums of sparse matrices, which they compute for CSR only. A sum with a CSC
  matrix B is computed as its transpose, so the provider's result is CSC too.

### Products and sums

`SecondOperand` in `sparse_api.cpp` finds the handle of the second matrix on the first one's
provider: its own if it is bound there or has one as its Baseline provider, else a temporary one. An
Adapter's `spgemm()` and `add()` show the result in whatever format and order the library made, and
the plan code (`makeLines()`) turns that into sorted, zero-based CSR. So no Adapter has to sort, and
none is trusted to have.

The result's size is checked first, in `sparse_products.cpp`: `productExceeds()` settles most
products from the sizes and row lengths, and counts only the rest. The plan keeps the number of
entries it announced, and refuses a later result with another number before it writes anything.

### BSR

A BSR matrix with blocks of one entry becomes a CSR matrix over the same arrays when it is created,
so every provider that has CSR takes it. That is the only case where BSR arrays read as something
else without a copy: the transpose of CSR is CSC, but the transpose of BSR is a format neither library
has, and the other layout of a block means the transposed block.

### oneMKL

The oneMKL Adapter is used only when `mkl` is configured. It calls the plain `mkl_sparse_*` names
for LP64 matrices and the `_64` names for ILP64 ones, so one library serves both widths, and it
shares that library with a dense Slot that selected the same file.

### AOCL-Sparse

The AOCL-Sparse Adapter is used only when `aocl` is configured. The library's LP64 and ILP64 builds
have the same names, so the Adapter finds out which it has by creating a tiny matrix that only one of
them accepts (`libraryWidth()`), and declines the matrices of the other width. AOCL-Sparse's own way
to pass new values writes them into the caller's array, so changed values always mean a new handle.
It takes its thread count from OpenMP, so the Adapter sets the calling thread's count when a
program asked BLASius for one.

### Arm

There is no Adapter for a vendor's sparse library on aarch64: the reference provider serves it. The
sparse tests have run there under emulation (qemu) only, never on Arm hardware.

## Testing the vendor Adapters

`test_sparse_vendors.cpp` runs every format, attribute, base, datatype and operation, and every pair
of them for products and sums, against a dense
oracle and the reference provider, and checks which of them the vendor ran. It skips a vendor whose
library isn't found. Configure with `BLASIUS_TEST_MKL_RT` and `BLASIUS_TEST_AOCL_SPARSE_LIB`
([Running every test](../DEVELOPMENT.md#running-every-test)), or name the libraries for one run:

```sh
BLASIUS_TEST_MKL_LIB=<venv>/lib/libmkl_rt.so.3 \
BLASIUS_TEST_AOCL_SPARSE_LIB=<aocl>/lib_LP64/libaoclsparse.so \
    build/default/src/sparse/blasius_sparse_vendor_tests
```

`sparse_vendors.test_aocl_sparse_provider` and its `_64` form run the same cases on a stand-in for
AOCL-Sparse at each width. The ILP64 one is the only test of an ILP64 AOCL-Sparse so far.

`tests/sparse/check_scipy.py` compares products, sums and BSR with SciPy on any provider
([Python tests](../DEVELOPMENT.md#python-tests)).

Why BLASius owns this interface:
[GPU and sparse surface design](../GPU_SPARSE.md#3-why-blasius-owns-the-sparse-interface).

Terms: [Slot](../glossary.md), [Swap](../glossary.md), [Active provider](../glossary.md).

## `src/sparse/sparse_slots.hpp`

```{doxygenfile} sparse_slots.hpp
:project: blasius-internals
```

## `src/sparse/sparse_slots.cpp`

```{doxygenfile} sparse_slots.cpp
:project: blasius-internals
```

## `src/sparse/sparse_api.cpp`

```{doxygenfile} sparse_api.cpp
:project: blasius-internals
```

## `src/sparse/sparse_adapter.hpp`

```{doxygenfile} sparse_adapter.hpp
:project: blasius-internals
```

## `src/sparse/borrowed_arrays.hpp`

```{doxygenfile} borrowed_arrays.hpp
:project: blasius-internals
```

## `src/sparse/borrowed_arrays.cpp`

```{doxygenfile} borrowed_arrays.cpp
:project: blasius-internals
```

## `src/sparse/conversion.hpp`

```{doxygenfile} conversion.hpp
:project: blasius-internals
```

## `src/sparse/conversion.cpp`

```{doxygenfile} conversion.cpp
:project: blasius-internals
```

## `src/sparse/stored_entries.hpp`

```{doxygenfile} stored_entries.hpp
:project: blasius-internals
```

## `src/sparse/sparse_products.hpp`

```{doxygenfile} sparse_products.hpp
:project: blasius-internals
```

## `src/sparse/sparse_products.cpp`

```{doxygenfile} sparse_products.cpp
:project: blasius-internals
```

## `src/sparse/scalar_abi.hpp`

```{doxygenfile} scalar_abi.hpp
:project: blasius-internals
```

## `src/sparse/reference_provider.cpp`

```{doxygenfile} reference_provider.cpp
:project: blasius-internals
```

## `src/sparse/mkl_adapter.cpp`

```{doxygenfile} mkl_adapter.cpp
:project: blasius-internals
```

## `src/sparse/aocl_adapter.cpp`

```{doxygenfile} aocl_adapter.cpp
:project: blasius-internals
```
