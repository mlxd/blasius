# Sparse operations

BLASius has a sparse interface of its own, in C and C++. It works with no setting, on a built-in
reference provider; [oneMKL and AOCL-Sparse](#choose-the-provider) are opt-ins.

- **Matrices:** CSR, CSC, COO and BSR, in single and double precision, real and complex, with 32-bit or
  64-bit indices.
- **Operations:** products with a vector or a dense matrix, triangular solves, products and sums of two
  sparse matrices, and conversion between the formats.
- **It is experimental:** it may change in any 0.x minor release.

It is separate from the dense dispatch, and every call returns a status
([why BLASius owns the interface](GPU_SPARSE.md#3-why-blasius-owns-the-sparse-interface)). The
[C API reference](api/c.md#sparse-surface) has every function. Python has no sparse calls.

## A first example

```c
#include <blasius/blasius_sparse.h>

/* [ 1 0 2 ]
   [ 0 3 0 ]   as zero-based CSR, borrowed (see the rules for the caller)
   [ 4 0 5 ] */
const int row_ptr[] = {0, 2, 3, 5};
const int col_ind[] = {0, 2, 1, 0, 2};
double    values[]  = {1, 2, 3, 4, 5};

blasius_sparse_mat* a = NULL;
blasius_sparse_create_csr_d(&a, 3, 3, 5, row_ptr, col_ind, values);
/* ILP64 indices: blasius_sparse_create_csr_d_64(...) */

double x[3] = {1, 2, 3}, y[3];
blasius_sparse_spmv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, a, x, 0.0, y); /* y = A x */

double b[6] = {1, 2, 3, 4, 5, 6}, c[6];                 /* row-major 3x2 */
blasius_sparse_spmm_d(BLASIUS_SPARSE_ROW_MAJOR, BLASIUS_SPARSE_NO_TRANS, 1.0, a, b, 2, 2, 0.0, c, 2);

values[2] = 30;                    /* new values in the same structure: */
blasius_sparse_values_changed(a);  /* say so before the next operation  */

blasius_sparse_destroy(a);
```

`op` is `BLASIUS_SPARSE_NO_TRANS`, `_TRANS` or `_CONJ_TRANS`; dense matrices are
`BLASIUS_SPARSE_ROW_MAJOR` or `BLASIUS_SPARSE_COL_MAJOR`.

## Datatypes

The last letter of a function is its datatype: `s`, `d`, `c` or `z`. The
operations take 32-bit and 64-bit matrices alike, so only the create functions have a `_64`
form. A matrix's operations must have its datatype; any other is `BLASIUS_SPARSE_TYPE_MISMATCH`,
and the output is untouched. As in CBLAS, complex scalars and arrays are passed as pointers:

```c
double _Complex vz[5] = {1 + 2*I, 2, 3 - 1*I, 4, 5*I}, xz[3] = {1, I, 2}, yz[3];
const double _Complex one = 1, zero = 0;
blasius_sparse_mat* h = NULL;
blasius_sparse_create_csr_z(&h, 3, 3, 5, row_ptr, col_ind, vz);
blasius_sparse_spmv_z(BLASIUS_SPARSE_CONJ_TRANS, &one, h, xz, &zero, yz);  /* yz = A^H xz */
blasius_sparse_destroy(h);
```

## Rules for the caller

BLASius checks none of these:

- **Arrays.** `row_ptr`, `col_ind` and `values` must outlive the handle, and the structure
  (`row_ptr`, `col_ind`) must not change while it lives.
- **Values.** They may change. Call `blasius_sparse_values_changed` on every handle over the
  array before its next operation. Without it a provider that keeps its own copy gives results
  from the old values, and still returns `BLASIUS_SPARSE_OK`.
- **Structure.** `row_ptr[0] == 0`, `row_ptr[rows] == nnz`, `row_ptr` never decreases, and
  every column index is in `[0, cols)`. Column indices within a row may be in any order, and
  duplicates are summed. CSC is the same with rows and columns exchanged. Any other structure is
  undefined behaviour.
- **Threads.** One handle is used by one thread at a time. Several handles over the same
  arrays, one per thread, are fine.
- **Overlap.** `x` and `y` (`B` and `C`) must not overlap, nor may the output overlap the
  matrix's arrays.
- **NaN.** `alpha == 0` does not promise that a NaN or an infinity in `x`, `B` or the matrix is
  ignored.

## Describe any matrix

`blasius_sparse_create` takes a descriptor, which names the format,
datatype, index widths, base and structure. The `create_csr` functions are its short form. Zero
means CSR, 32-bit indices, zero-based, general; only the datatype must be stated.

```c
blasius_sparse_desc d = {0};
d.dtype = BLASIUS_SPARSE_DTYPE_D;
d.rows = 3; d.cols = 3; d.nnz = 5;
d.offsets = row_ptr; d.indices = col_ind; d.values = values;
blasius_sparse_create(&a, &d);
```

| Field | Values, the default first |
|---|---|
| `format` | `BLASIUS_SPARSE_FORMAT_CSR`; `_CSC`: `offsets` count columns and `indices` are rows; `_COO`: `offsets` is the row of each entry and `indices` its column, in any order; `_BSR`: CSR of dense [blocks](#blocks-bsr) |
| `block_rows`, `block_cols`, `block_layout` | 0 but for BSR, where all three are required: the shape of a block, and `BLASIUS_SPARSE_ROW_MAJOR` or `_COL_MAJOR` for the order of the values in it |
| `offset_width`, `index_width` | `BLASIUS_WIDTH_LP64`: `int`; `BLASIUS_WIDTH_ILP64`: `int64_t`. 64-bit offsets with 32-bit indices are fine, for many entries in few columns, and such a matrix uses the ILP64 provider |
| `index_base` | 0; 1 for one-based offsets and indices, as in Fortran |
| `kind` | `BLASIUS_SPARSE_KIND_GENERAL`; `_SYMMETRIC`, `_HERMITIAN`, `_TRIANGULAR`: only one triangle is read, which `fill` names (`BLASIUS_SPARSE_FILL_LOWER` or `_UPPER`) |
| `diag` | `BLASIUS_SPARSE_DIAG_NON_UNIT`; `_UNIT`, for a triangular matrix: ones, whatever is stored |

### Blocks (BSR)

`offsets` has one entry per row of blocks and one more, `indices` holds the
column of each block, and `values` holds the blocks one after the other, each with all its places.
`rows` and `cols` count entries, as for every format, and must be multiples of the block's shape;
`nnz` counts blocks. With a base of 1, the offsets and the block columns start at 1. A symmetric
or triangular matrix may have blocks that cross the diagonal: only the triangle's entries are read.

```c
/* [ 1 2 0 0 ]
   [ 3 4 0 0 ]   as 2x2 blocks by rows
   [ 0 0 5 6 ]
   [ 0 0 7 8 ] */
const int    block_ptr[] = {0, 1, 2}, block_ind[] = {0, 1};
const double blocks[]    = {1, 2, 3, 4,  5, 6, 7, 8};

blasius_sparse_mat* m = NULL;
blasius_sparse_desc e = {0};
e.format = BLASIUS_SPARSE_FORMAT_BSR;
e.dtype = BLASIUS_SPARSE_DTYPE_D;
e.block_rows = 2; e.block_cols = 2; e.block_layout = BLASIUS_SPARSE_ROW_MAJOR;
e.rows = 4; e.cols = 4; e.nnz = 2;
e.offsets = block_ptr; e.indices = block_ind; e.values = blocks;
blasius_sparse_create(&m, &e);
```

## Triangular solves

`blasius_sparse_trsv_<t>` solves `op(A) x = alpha b` for one right-hand
side, and `blasius_sparse_trsm_<t>` for the columns of a dense matrix. The matrix must be
triangular. One set of arrays can hold both factors of `A = L U`, each a handle of its own:

```c
blasius_sparse_mat *l = NULL, *u = NULL;
d.kind = BLASIUS_SPARSE_KIND_TRIANGULAR;
d.fill = BLASIUS_SPARSE_FILL_LOWER; d.diag = BLASIUS_SPARSE_DIAG_UNIT;
blasius_sparse_create(&l, &d);
d.fill = BLASIUS_SPARSE_FILL_UPPER; d.diag = BLASIUS_SPARSE_DIAG_NON_UNIT;
blasius_sparse_create(&u, &d);

blasius_sparse_trsv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, l, x, y);  /* L y = x */
blasius_sparse_trsv_d(BLASIUS_SPARSE_NO_TRANS, 1.0, u, y, x);  /* U x = y */
```

A zero on the diagonal, stored or missing, is `BLASIUS_SPARSE_SINGULAR` on every provider, with
the output untouched.

## Convert between formats

`blasius_sparse_convert_plan` says how many entries `op(A)` has in another format,
and `blasius_sparse_plan_fill` writes it into arrays you allocate. The result is zero-based, in
order, with duplicates summed, and has the matrix's own datatype and integer types. So converting
to the same format sorts a matrix. The matrix must outlive the last fill.

```c
int64_t nnz = 0;
blasius_sparse_plan* plan = NULL;
blasius_sparse_convert_plan(&plan, BLASIUS_SPARSE_NO_TRANS, a, BLASIUS_SPARSE_FORMAT_CSC, &nnz);
int*    col_ptr = malloc((3 + 1) * sizeof *col_ptr);   /* columns + 1; for COO, nnz rows */
int*    row_ind = malloc(nnz * sizeof *row_ind);
double* v       = malloc(nnz * sizeof *v);
blasius_sparse_plan_fill(plan, col_ptr, row_ind, v);
blasius_sparse_plan_destroy(plan);
```

To BSR, `blasius_sparse_convert_bsr_plan` also takes the shape and the layout of the blocks. It
counts blocks, so `values` needs `nnz * block_rows * block_cols` places. A block is there when it
has an entry, and its other places are zero:

```c
blasius_sparse_convert_bsr_plan(&plan, BLASIUS_SPARSE_NO_TRANS, m, 1, 2, BLASIUS_SPARSE_ROW_MAJOR, &nnz);
```

A conversion is the only thing that makes a second copy of a matrix in another format. No
operation converts behind your back.

## Products and sums of sparse matrices

`blasius_sparse_spgemm_plan` computes `op(A) op(B)` and
`blasius_sparse_add_plan_<t>` computes `alpha op(A) + B`. Both return a plan, which is filled and
destroyed like a conversion's:

```c
blasius_sparse_spgemm_plan(&plan, BLASIUS_SPARSE_TRANS, a, BLASIUS_SPARSE_NO_TRANS, a, &nnz);  /* A^T A */
int*    c_ptr = malloc((3 + 1) * sizeof *c_ptr);       /* rows of the result + 1 */
int*    c_ind = malloc(nnz * sizeof *c_ind);
double* c_val = malloc(nnz * sizeof *c_val);
blasius_sparse_plan_fill(plan, c_ptr, c_ind, c_val);

values[2] = 3;                       /* the same structure with new values: */
blasius_sparse_values_changed(a);
blasius_sparse_plan_fill(plan, c_ptr, c_ind, c_val);   /* computes them again */
blasius_sparse_plan_destroy(plan);
```

- The result is a general matrix in zero-based CSR, whatever the operands' formats. The columns of
  each row are in ascending order, each once, on every provider.
- It has an entry wherever the structures of the operands give one, also when its value comes to
  zero. So `nnz` doesn't change with the values.
- The operands must have the same datatype and the same integer types, or the status is
  `BLASIUS_SPARSE_TYPE_MISMATCH`. Formats, bases and attributes may differ, and A and B may be the
  same matrix. The result has the operands' datatype and integer types.
- Both operands must outlive the last fill.
- A result with more entries than 32-bit offsets can count is `BLASIUS_SPARSE_OVERFLOW`, and no plan
  is made. Two 32-bit matrices with short arrays can have such a product. Use 64-bit offsets for it.
- The calls run on A's provider.

## Prepare for many calls (opt-in)

`blasius_sparse_optimize` lets the provider analyse the
matrix, and perhaps copy it into a faster form, for the calls you describe. It costs time and
memory, changes no result, and is never done unasked. The reference provider has nothing to
prepare and returns `BLASIUS_SPARSE_OK`. `blasius_sparse_values_changed` drops what was
prepared; call `optimize` again if it is still worth its cost.

```c
blasius_sparse_hint h = {0};
h.task = BLASIUS_SPARSE_TASK_SPMV;   /* or _TRSV; for _SPMM and _TRSM, also h.layout and h.ncols */
h.op = BLASIUS_SPARSE_NO_TRANS;
h.expected_calls = 1000;
blasius_sparse_optimize(a, &h);
```

## Sparse from C++

`blasius::sparse_mat` owns the handle and destroys it in its destructor
(move-only); the arrays stay borrowed, under the same rules. One name covers every datatype and
width:

```cpp
const std::array<int, 4> row_ptr{0, 2, 3, 5};
const std::array<int, 5> col_ind{0, 2, 1, 0, 2};
std::array<double, 5> values{1, 2, 3, 4, 5};
if (auto a = blasius::sparse_create_csr(3, 3, row_ptr, col_ind, values)) {   // nnz = values.size()
    std::array<double, 3> x{1, 2, 3}, y{};
    auto r = blasius::sparse_spmv(blasius::sparse_op::no_trans, 1.0, *a, x, 0.0, y);
    values[2] = 30;
    r = a->values_changed();
}   // the matrix is destroyed here
```

`blasius::sparse_spmm` takes the layout first, `blasius::sparse_create` a descriptor, and
`a->optimize(hint)` a hint. `blasius::sparse_trsv` and `sparse_trsm` are the solves. Spans too
short for the matrix's shape are `blasius::sparse_status::invalid_arg` before the C call. A
conversion's plan owns itself and checks the arrays it fills:

```cpp
if (auto plan = blasius::sparse_convert_plan(blasius::sparse_op::no_trans, *a, blasius::sparse_format::csc)) {
    std::vector<int> col_ptr(plan->offsets_size()), row_ind(plan->nnz());
    std::vector<double> v(plan->nnz());
    auto r = plan->fill(col_ptr, row_ind, v);
}
```

`blasius::sparse_convert_bsr_plan`, `sparse_spgemm_plan` and `sparse_add_plan` return the same
plan. `values_size()` is the number of values, which for BSR is more than `nnz()`:

```cpp
constexpr auto no_trans = blasius::sparse_op::no_trans;
if (auto plan = blasius::sparse_spgemm_plan(no_trans, *a, no_trans, *a)) {
    std::vector<int> c_ptr(plan->offsets_size()), c_ind(plan->nnz());
    std::vector<double> c_val(plan->values_size());
    auto r = plan->fill(c_ptr, c_ind, c_val);
}
```

## Statuses

| Status | Meaning |
|---|---|
| `BLASIUS_SPARSE_INVALID_ARG` | a null pointer, a bad dimension, or an enum value that is not a member; the output is untouched |
| `BLASIUS_SPARSE_UNSUPPORTED` | no provider serves the matrix or operation, or `sparse.on_missing=status` and its own provider doesn't; the output is untouched |
| `BLASIUS_SPARSE_PROVIDER_FAILURE` | the provider reported an error |
| `BLASIUS_SPARSE_ALLOC_FAILED` | out of memory; a failed create leaves the handle `NULL` |
| `BLASIUS_SPARSE_TYPE_MISMATCH` | the operation's datatype is not the matrix's, or two matrices differ in datatype or integer types; the output is untouched |
| `BLASIUS_SPARSE_SINGULAR` | a triangular solve found a zero on the diagonal; the output is untouched |
| `BLASIUS_SPARSE_OVERFLOW` | the result of a product, a sum or a conversion from BSR has more entries than its 32-bit offsets can count; there is no plan |

## Choose the provider

The default is `reference`, which is built in and serves everything. Two vendor libraries are
opt-ins, both experimental, on Linux x86_64 only:

| Word | Library | Needs |
|---|---|---|
| `mkl` | oneMKL, which serves both widths | 2024.1 or newer. Older ones return wrong results for some solves and products, and report success, so with one of those BLASius logs a Warning and every matrix goes to the Baseline provider |
| `aocl` | AOCL-Sparse, found beside AOCL's dense library | One library per width: matrices of a width that has none go to the Baseline provider |

```sh
BLASIUS_SPARSE_PROVIDER=mkl ./my_program
AOCL_ROOT=/opt/aocl/5.3.0/gcc BLASIUS_SPARSE_ALL_PROVIDER=aocl ./my_program
```

A path to one of these libraries works too. The setting has the same forms as for dense: one width, both,
or [the default one](CONFIGURATION.md#environment-variables). Sparse and dense have separate Slots, so
their providers are independent. If both use oneMKL, they share one loaded library and one thread pool.

You can Swap a sparse Slot at run time, with `blasius_set_provider(BLASIUS_SPARSE_LP64, ...)`. A failed
Swap keeps the old provider.

On aarch64 the reference provider serves sparse: there is no Adapter for Arm's sparse libraries.

[What each provider serves](internals/sparse.md#what-each-provider-serves) lists the formats and
operations that `mkl` and `aocl` leave to the Baseline provider.

## Which provider runs a call

A matrix binds to the provider that is Active for its width when
it is created and stays on it until destroyed, whatever later Swaps do. Two things go to the
sparse Baseline provider instead, by default the reference provider:

- a matrix its provider declines at creation, for good;
- a single operation its provider lacks, or whose sizes it can't take (for an LP64 matrix, the
  vendors take 32-bit sizes only). The call succeeds, the matrix stays where it is, and the first such call per operation,
  provider and width logs a Warning.

| Query | Reports |
|---|---|
| `blasius_sparse_provider_name(width)` | the Active provider of a Slot; `NULL` for a width that is not a `blasius_width`, and for a Slot left without one by `abort` or `status` |
| `blasius_sparse_matrix_provider_name(mat)` | the provider a matrix is bound to |
| `blasius_sparse_matrix_last_provider_name(mat)` | the provider that ran the matrix's last operation; `NULL` before the first |

## Missing operations and providers

When a provider can't serve something, by default the Baseline provider steps in, as above. To
refuse that, set `on_missing`, which covers dense and sparse, or `sparse.on_missing`, which covers
sparse alone and wins over `on_missing` there:

```sh
BLASIUS_ON_MISSING=abort ./my_program                                    # dense and sparse
BLASIUS_SPARSE_ON_MISSING=status ./my_program                            # sparse only
BLASIUS_ON_MISSING=abort BLASIUS_SPARSE_ON_MISSING=baseline ./my_program # dense only
```

| Value | An operation the matrix's provider lacks | A matrix its provider declines, or a named provider that can't be used |
|---|---|---|
| `baseline` (default) | the Baseline provider runs it, with the Warning | the matrix goes to the Baseline provider; the Slot goes to the reference provider, with a Warning |
| `abort` | the call logs an Error and aborts | the create call logs an Error and aborts |
| `status` (`sparse.on_missing` only) | `BLASIUS_SPARSE_UNSUPPORTED`, the output untouched | `BLASIUS_SPARSE_UNSUPPORTED`, the handle `NULL` |

- Under `baseline`, a configured sparse Baseline provider that lacks the operation too is not the
  end: the reference provider lies under it and serves everything.
- Under `abort` and `status`, no other provider is asked, the reference provider included. It makes
  no difference whether the configured Baseline provider has the operation.
- A Slot whose named provider can't be used has no Active provider then: every create call tries it
  again, and `blasius_set_provider` can name another. Queries and `blasius_load_all` never abort.
- `on_missing=status` is not a value: it is dropped with a Warning, like any bad value. A dense
  routine has no status to return.

In `blasius.toml` the key is `sparse.on_missing = "status"`. From code, in C, C++ and Python:

```c
blasius_set_sparse_on_missing(BLASIUS_SPARSE_ON_MISSING_STATUS);
```

```cpp
auto st = blasius::set_sparse_on_missing(blasius::sparse_on_missing::status);
```

```pycon
>>> import blasius
>>> blasius.set_sparse_on_missing(blasius.sparse_on_missing.status)
status.ok
```
