---
status: accepted
---

# The sparse interface: one descriptor to create, typed operations

No C interface for sparse matrices spans vendors, so BLASius owns one (`blasius_sparse.h`). It has to carry four datatypes, two index widths, four storage formats and several operations onto libraries that agree on none of the details, and grow into that without changing what is already there. It is experimental: ADR 0005 allows a break at each 0.x minor, and this record exists so that none is planned.

## Decision

- **Creation takes a descriptor.** `blasius_sparse_create(mat, desc)` reads a `blasius_sparse_desc`: format, datatype, offset and index width, index base, what the entries stand for (`kind`, `fill`, `diag`), block shape, sizes and three borrowed arrays. Its shape is complete now. A value that is not served yet is `BLASIUS_SPARSE_UNSUPPORTED`; a value that is not a member, or contradicts another field, is `BLASIUS_SPARSE_INVALID_ARG`. Zero means the common case for every field except the datatype, where 0 is no member, so that a forgotten one is caught. `blasius_sparse_create_csr_<t>[_64]` are short forms for CSR.
- **Operations are typed by datatype only.** `blasius_sparse_spmv_d`: the compiler checks the scalars and vectors, and the matrix knows its own width, so there is no `_64` form. Sizes are 64-bit. Complex scalars and vectors are `const void*` and `void*`, as in CBLAS. An operation of another datatype than the matrix's is `BLASIUS_SPARSE_TYPE_MISMATCH`.
- **Attributes belong to the matrix, not to the call.** A provider must know at creation whether it can take a symmetric or triangular matrix. Two views of the same arrays (the L and U of one factorisation) are two handles.
- **The caller's arrays are the source of truth.** They are borrowed. Whatever a provider holds is derived from them and can be rebuilt or bypassed.
- **Changed values are announced.** `blasius_sparse_values_changed` makes later operations use the new values by building the provider's handle again. The structure can't change.
- **Preparation is explicit.** `blasius_sparse_optimize` passes a hint (operation, `op`, layout, number of dense columns, expected calls) to the provider. BLASius never asks for it unprompted, because it costs time and a copy. `values_changed` drops what was prepared rather than repeating it, since only the caller knows whether it is still worth it.
- **An operation the provider lacks is served by the Baseline provider**, whole, from the same arrays (the rule of ADR 0008). The call returns `BLASIUS_SPARSE_OK`, so portable code needs no fallback of its own. The matrix stays bound to its provider. It is visible in two places: `blasius_sparse_matrix_last_provider_name` names the provider that ran the matrix's last operation, and the first case per operation, provider and width logs a Warning (`BLASIUS_LOG_EVENT_GAP_ROUTED`). The query answers after the call, because the reason can be an argument: oneMKL's 32-bit interface can't take a leading dimension beyond 2^31. The reference provider lies under a configured Baseline provider and serves every operation.
- **A CSC matrix is a CSR matrix of its transpose, over the same arrays.** Where a provider has an operation for CSR and not for CSC, its Adapter asks for the transposed operation on that view before the call counts as a Gap. Nothing is converted or copied: rows and columns change places, `fill` becomes the other triangle, and a Hermitian matrix becomes its conjugate. `no_trans` and `trans` always have a counterpart on the view, and so has every `conj_trans` of a real matrix. The `conj_trans` of a complex matrix would have to conjugate without transposing, which no provider offers. It is exact for a Hermitian matrix (`trans` on the view) and a symmetric one (`conj_trans` on the view); for a general or triangular one it stays a Gap. The provider ran the call, so nothing is logged and the queries name it. COO has no such view.
- **A result the provider gets wrong is a Gap.** An Adapter leaves out what tests show its library computes wrongly while it reports success, and the Baseline provider serves that.
- **A conversion is asked for, and written into the caller's arrays.** `blasius_sparse_convert_plan` returns an opaque plan and the number of entries, and `blasius_sparse_plan_fill` writes CSR, CSC or COO: zero-based, in order, each place once, whichever provider ran it. The result has the matrix's datatype, integer types and attributes. BSR needs a block shape too, so it has a call of its own, `blasius_sparse_convert_bsr_plan`.
- **Products and sums of two sparse matrices are plans as well.** `blasius_sparse_spgemm_plan` and `blasius_sparse_add_plan_<t>` count, and `blasius_sparse_plan_fill` writes zero-based CSR with sorted columns, whichever provider ran it. The product has no scalar and so no datatype suffix. The plan holds the computed result, so a library that computes in one step is asked once; a fill after `values_changed` on either operand computes it again. Attributes are applied, so the result is a general matrix. Its structure follows from the operands' structure alone: a value that comes to zero stays, and the count the caller sized the arrays by holds for new values. A provider that breaks this gets `BLASIUS_SPARSE_PROVIDER_FAILURE`, not a write past the arrays.
- **Two operands, one provider.** The call runs on the first operand's provider, which is handed the second one's arrays. If the second matrix has no handle there, the Adapter makes one over the same arrays for that call. A second operand that this provider declines makes the call a Gap. Operands of different datatypes or integer types are `BLASIUS_SPARSE_TYPE_MISMATCH`.
- **A result its offsets can't count is a status.** Two LP64 matrices can have a product with more than 2^31 - 1 entries, and expanding the blocks of a BSR matrix can give as many. That is `BLASIUS_SPARSE_OVERFLOW`, found by BLASius before any provider is asked, so that no library's wrapped count is trusted.
- **A BSR block has any shape that divides the matrix, and either layout.** The attributes apply to entries, not blocks. A matrix with blocks of one entry is a CSR matrix over the same arrays, and is created as one. No other reading of BSR arrays without a copy makes the layout or shape a provider lacks into one it has, so those matrices are declined.
- **A singular triangular matrix is found before any provider is asked.** The vendors disagree on a zero in the diagonal, and some divide by it. BLASius looks once after each change of the values and returns `BLASIUS_SPARSE_SINGULAR`.
- **64-bit offsets with 32-bit indices belong to the ILP64 Slot.** Indices wider than offsets are invalid.
- **A matrix the provider can't take is declined at creation**, and moves to the Baseline provider for good. Nothing converts it silently: that would cost a second copy the caller can't see.
- **The user can refuse the Baseline provider.** `on_missing` governs sparse as it governs dense (ADR 0008), and `sparse.on_missing` overrides it for sparse alone. The choice covers three cases: an operation the matrix's provider lacks, a matrix its provider declines at creation, and a named sparse provider that can't be used.

  | Choice | Effect |
  |---|---|
  | `baseline` (default) | The Baseline provider serves it, then the reference provider, as above |
  | `abort` | The create or operation call logs an Error and aborts, as a dense Gap does |
  | `status` | The call returns `BLASIUS_SPARSE_UNSUPPORTED`; a create leaves the handle NULL, an operation leaves its output untouched |

  Under `abort` and `status` neither the configured Baseline provider nor the reference provider is asked, or opened, so the outcome doesn't depend on what they have. A Slot whose named provider can't be used then has no Active provider, and each later create tries it again. Queries and `blasius_load_all` report that and never abort.
- **One thread at a time per handle.** The vendor interfaces don't promise that a shared handle is safe. Threads that share a matrix each create a handle over the same arrays.
- **The C++ wrapper drops the suffixes.** `blasius::sparse_create_csr`, `sparse_spmv`, `sparse_spmm`, `sparse_trsv` and `sparse_trsm` are overloads on the span types.

## How the rest fits

Each step adds members, functions and overloads; none changes a signature or the meaning of a value.

| To come | How it fits |
|---|---|
| A provider that copies at creation, or whose own update call is unsafe | `values_changed` is defined by its effect, and rebuilding is what an Adapter does by default |

## Considered options

- **A function per datatype, width and format.** 32 create functions for four formats, 48 with mixed widths, and a new set for each attribute.
- **One generic call with type tags** (`const void*` everywhere). Fewest functions, but the compiler checks nothing: a `float` vector given to a `double` matrix is read past its end.
- **Forbidding changes to the values.** Simple, but a time-stepping code would destroy and create a handle at each step, and nothing would tell a caller who forgot.
- **Seeing changes without being told.** oneMKL (2026.1) follows a change until the matrix is optimised; then it keeps using its copy and returns success.
- **The vendor's own update call.** One writes the new values into the caller's array, which the interface promises not to do.
- **Always returning a status for an operation the provider lacks.** Honest, but every Consumer would write the same fallback. It is the `status` choice, for a Consumer that has one.
- **Leaving sparse out of `on_missing`.** A user who asks for no silent fallback would still get one on sparse.
- **Declining the whole matrix for one missing operation.** The later operations aren't known at creation, and a rare one would cost the fast path of the common one.
- **Converting a CSC matrix for a provider that only takes CSR.** It serves the calls the view can't, but it is the hidden second copy this record rules out. The caller can ask for the conversion.
- **Conjugating the vectors around a call on the view.** That is exact for the complex `conj_trans`, but needs a copy of `x` or `B`, which are read-only, and a second pass over the output.
- **Output arrays allocated by the provider or by BLASius.** The caller would have to free them with a matching call, which goes wrong when the program uses another allocator.
- **A product computed in two calls to the provider**, one for the structure and one for the values. It saves work when only the values change, but the vendors disagree on what the first stage returns, and the result would have to stay in the library's hands between the calls either way.
- **Leaving out entries whose value is zero.** The count would then depend on the values, and a second fill could need larger arrays than the caller has.
- **Finding the overflow from the provider's count.** A count that wrapped looks like any other number.
- **A lock in each handle.** It would serialise threads that a handle each lets run in parallel.

## Consequences

- A caller who changes the values and says nothing may get stale results with a success status. No provider can detect it, so the rule stands first in the header.
- An operation served by the Baseline provider can be much slower than the matrix's own provider. The Warning and the query are how to notice.
- A product of LP64 matrices is counted before it is computed when the row lengths leave it open whether it fits, which takes about as long as the product in plain loops.
- `values_changed` costs about as much as creation, on every provider that keeps a handle.
