# Failures and limitations

What BLASius does when a provider, a routine or an argument is not what a call needs, and what it
can't do.

## Failure behaviour

| What happened | What BLASius does | To change it |
|---|---|---|
| The provider you named can't be used | logs a Warning (event `provider_substituted`), and the Baseline provider serves the Slot | `on_missing=abort` makes it fail |
| A Swap to a provider fails | returns a `blasius_status`; the old provider goes on serving | |
| The Active provider lacks a routine (a **Gap**) | the Baseline provider serves the call, with one Warning per routine and width | `on_missing=abort`, or another `baseline` |
| Neither the Active nor the Baseline provider has it (an **Unserved routine**) | a LAPACK routine that has an `info` [returns a reserved value](#unserved-routines-and-the-reserved-info-band); any other logs an Error and aborts | a `baseline` that has the routine; `fortran.unserved=abort` |
| There is no provider at all | logs an Error that names the settings, and aborts | name a provider |

- `on_missing=abort` turns every Gap and every Unserved call into a logged abort, dense and sparse.
  `sparse.on_missing` chooses separately for sparse, where a call can also
  [return a status](SPARSE.md#missing-operations-and-providers).
- To see what BLASius tried, set `BLASIUS_LOG=info`. To get the messages in your own logger, set
  [a log sink](API_C.md#log-sink-from-c).
- To find the Gaps of a provider before a call hits one, ask for the
  [coverage](API_C.md#coverage-from-c).

## Unserved routines and the reserved `info` band

A LAPACKE routine that returns `lapack_int` (2440 of the 2483, `_work` variants included) reports
an Unserved call through its `info`:

```c
lapack_int info = LAPACKE_dgesvxx(102 /* column-major */, 'E', 'N', n, nrhs, a, lda, af, ldaf, ipiv, &equed,
                                  r, c, b, ldb, x, ldx, &rcond, &rpvgrw, berr, 3, err_norm, err_comp, 0, NULL);
if (blasius_lapack_info_is_blasius(info)) {
    /* x, b and every other argument are as they were: no provider ran the call. */
    fprintf(stderr, "dgesvxx: %s\n", blasius_status_string(blasius_lapack_info_status(info)));
}
```

- The value is `BLASIUS_LAPACK_INFO_UNSERVED`, −1112735745 at both widths. It lies in a band of 64K
  values that BLASius reserves, far from netlib's codes.
- **No argument is read or written.** Every output holds what it held before.
- BLASius logs one Error per routine, width and provider pair, so a caller that ignores `info` still
  sees it.
- **A workspace query** (`lwork = -1`) can be Unserved too. Check `info` before you read `work[0]`.

A routine with **no `info`** aborts when it is Unserved: every CBLAS routine, and the 40 LAPACKE
ones that return a float (`?lange`, `?lamch`, `?lansy`, ...). A made-up result would silently
corrupt whatever the caller computes from it. The message names the setting to change:
`BLASIUS_DENSE_BASELINE`, or `dense.baseline` in `blasius.toml`. With the Shipped baseline as the
Baseline provider this never happens for a C name: everything it lacks returns `info`.

### Read every `info`

| `info` | Meaning |
|---|---|
| 0 | the call succeeded |
| positive | the call ran, but the maths or the data has a problem (a singular factor, no convergence). The routine's documentation says what the number means |
| `-i` | argument `i` is illegal, or held a NaN when the NaN check is on |
| `-1010`, `-1011` | LAPACKE could not allocate a work or a transpose buffer |
| in the BLASius band | the routine is Unserved |

After a negative `info`, the outputs mean nothing. `blasius_lapack_info_classify` sorts any `info`,
at either width:

```c
lapack_int info = LAPACKE_dgesv(102 /* column-major */, n, nrhs, a, lda, ipiv, b, ldb);
switch (blasius_lapack_info_classify(info)) {
case BLASIUS_LAPACK_INFO_KIND_OK:
    break;                                              /* b holds the solution */
case BLASIUS_LAPACK_INFO_KIND_NUMERICAL:
    fprintf(stderr, "dgesv: U(%d,%d) is exactly zero\n", (int)info, (int)info);
    break;                                              /* it ran, but A is singular */
default:                                                /* it failed: b is not a solution */
    fprintf(stderr, "dgesv failed: info %ld\n", (long)info);
    break;
}
```

Keep the `default:`, because a later 0.N minor may add a kind. In C++,
[`blasius::lapack_info_result`](API_CXX.md#check-a-lapack-info) does the same as an `expected`; Python can
[recognise an Unserved call](API_PYTHON.md#decode-a-lapack-info).

### Ignoring `info` is a compiler warning

`blasius.h` marks every LAPACKE routine that returns `lapack_int` as must-use, so a call that drops
`info` warns by default (`-Wunused-result`). `-Werror=unused-result` makes it an error.

- **To drop it on purpose,** cast to void: `(void)LAPACKE_dgesv(...);`. GCC honours the cast only in
  C23 and in C++17 and later. Before that, store the value:
  `lapack_int info = LAPACKE_dgesv(...); (void)info;`. Clang honours both.
- **No warning** for routines without an `info`, or for code that uses the stock `lapacke.h`,
  `BLASIUS_COMPAT` or the compat libraries.

### What the Shipped baseline can't serve

In a default configuration these routines are Unserved. They are the extra-precise drivers
(`?*rfsx`, `?*svxx`), which need XBLAS and are not in the reference LAPACK that the Shipped baseline
is built from. Only the platforms below have a list.

<details>
<summary>The 72 routines</summary>

<!-- unserved-list:linux-x86_64 -->
- **linux-x86_64**, both widths (72): `LAPACKE_sgbrfsx`, `LAPACKE_dgbrfsx`, `LAPACKE_cgbrfsx`, `LAPACKE_zgbrfsx`, `LAPACKE_sgbsvxx`, `LAPACKE_dgbsvxx`, `LAPACKE_cgbsvxx`, `LAPACKE_zgbsvxx`, `LAPACKE_sgerfsx`, `LAPACKE_dgerfsx`, `LAPACKE_cgerfsx`, `LAPACKE_zgerfsx`, `LAPACKE_sgesvxx`, `LAPACKE_dgesvxx`, `LAPACKE_cgesvxx`, `LAPACKE_zgesvxx`, `LAPACKE_cherfsx`, `LAPACKE_zherfsx`, `LAPACKE_chesvxx`, `LAPACKE_zhesvxx`, `LAPACKE_sporfsx`, `LAPACKE_dporfsx`, `LAPACKE_cporfsx`, `LAPACKE_zporfsx`, `LAPACKE_sposvxx`, `LAPACKE_dposvxx`, `LAPACKE_cposvxx`, `LAPACKE_zposvxx`, `LAPACKE_ssyrfsx`, `LAPACKE_dsyrfsx`, `LAPACKE_csyrfsx`, `LAPACKE_zsyrfsx`, `LAPACKE_ssysvxx`, `LAPACKE_dsysvxx`, `LAPACKE_csysvxx`, `LAPACKE_zsysvxx`, `LAPACKE_sgbrfsx_work`, `LAPACKE_dgbrfsx_work`, `LAPACKE_cgbrfsx_work`, `LAPACKE_zgbrfsx_work`, `LAPACKE_sgbsvxx_work`, `LAPACKE_dgbsvxx_work`, `LAPACKE_cgbsvxx_work`, `LAPACKE_zgbsvxx_work`, `LAPACKE_sgerfsx_work`, `LAPACKE_dgerfsx_work`, `LAPACKE_cgerfsx_work`, `LAPACKE_zgerfsx_work`, `LAPACKE_sgesvxx_work`, `LAPACKE_dgesvxx_work`, `LAPACKE_cgesvxx_work`, `LAPACKE_zgesvxx_work`, `LAPACKE_cherfsx_work`, `LAPACKE_zherfsx_work`, `LAPACKE_chesvxx_work`, `LAPACKE_zhesvxx_work`, `LAPACKE_sporfsx_work`, `LAPACKE_dporfsx_work`, `LAPACKE_cporfsx_work`, `LAPACKE_zporfsx_work`, `LAPACKE_sposvxx_work`, `LAPACKE_dposvxx_work`, `LAPACKE_cposvxx_work`, `LAPACKE_zposvxx_work`, `LAPACKE_ssyrfsx_work`, `LAPACKE_dsyrfsx_work`, `LAPACKE_csyrfsx_work`, `LAPACKE_zsyrfsx_work`, `LAPACKE_ssysvxx_work`, `LAPACKE_dsysvxx_work`, `LAPACKE_csysvxx_work`, `LAPACKE_zsysvxx_work`
<!-- /unserved-list:linux-x86_64 -->

<!-- unserved-list:darwin-x86_64 -->
- **darwin-x86_64**, both widths (72): `LAPACKE_sgbrfsx`, `LAPACKE_dgbrfsx`, `LAPACKE_cgbrfsx`, `LAPACKE_zgbrfsx`, `LAPACKE_sgbsvxx`, `LAPACKE_dgbsvxx`, `LAPACKE_cgbsvxx`, `LAPACKE_zgbsvxx`, `LAPACKE_sgerfsx`, `LAPACKE_dgerfsx`, `LAPACKE_cgerfsx`, `LAPACKE_zgerfsx`, `LAPACKE_sgesvxx`, `LAPACKE_dgesvxx`, `LAPACKE_cgesvxx`, `LAPACKE_zgesvxx`, `LAPACKE_cherfsx`, `LAPACKE_zherfsx`, `LAPACKE_chesvxx`, `LAPACKE_zhesvxx`, `LAPACKE_sporfsx`, `LAPACKE_dporfsx`, `LAPACKE_cporfsx`, `LAPACKE_zporfsx`, `LAPACKE_sposvxx`, `LAPACKE_dposvxx`, `LAPACKE_cposvxx`, `LAPACKE_zposvxx`, `LAPACKE_ssyrfsx`, `LAPACKE_dsyrfsx`, `LAPACKE_csyrfsx`, `LAPACKE_zsyrfsx`, `LAPACKE_ssysvxx`, `LAPACKE_dsysvxx`, `LAPACKE_csysvxx`, `LAPACKE_zsysvxx`, `LAPACKE_sgbrfsx_work`, `LAPACKE_dgbrfsx_work`, `LAPACKE_cgbrfsx_work`, `LAPACKE_zgbrfsx_work`, `LAPACKE_sgbsvxx_work`, `LAPACKE_dgbsvxx_work`, `LAPACKE_cgbsvxx_work`, `LAPACKE_zgbsvxx_work`, `LAPACKE_sgerfsx_work`, `LAPACKE_dgerfsx_work`, `LAPACKE_cgerfsx_work`, `LAPACKE_zgerfsx_work`, `LAPACKE_sgesvxx_work`, `LAPACKE_dgesvxx_work`, `LAPACKE_cgesvxx_work`, `LAPACKE_zgesvxx_work`, `LAPACKE_cherfsx_work`, `LAPACKE_zherfsx_work`, `LAPACKE_chesvxx_work`, `LAPACKE_zhesvxx_work`, `LAPACKE_sporfsx_work`, `LAPACKE_dporfsx_work`, `LAPACKE_cporfsx_work`, `LAPACKE_zporfsx_work`, `LAPACKE_sposvxx_work`, `LAPACKE_dposvxx_work`, `LAPACKE_cposvxx_work`, `LAPACKE_zposvxx_work`, `LAPACKE_ssyrfsx_work`, `LAPACKE_dsyrfsx_work`, `LAPACKE_csyrfsx_work`, `LAPACKE_zsyrfsx_work`, `LAPACKE_ssysvxx_work`, `LAPACKE_dsysvxx_work`, `LAPACKE_csysvxx_work`, `LAPACKE_zsysvxx_work`
<!-- /unserved-list:darwin-x86_64 -->

</details>

The list is generated from the Shipped baseline's exports. The `docs.unserved_list` test fails when
this copy differs, and `cmake --build <build> --target blasius_unserved_list_update` rewrites it.

## Unserved Fortran routines

A Fortran LAPACK routine reports through its INFO argument. 1522 of the 1934 have
one that is an output:

| `fortran.unserved` | A routine with INFO | A routine without |
|---|---|---|
| `info` (default) | INFO is `BLASIUS_LAPACK_INFO_UNSERVED`, every other argument is untouched, one Error is logged | logs an Error and aborts |
| `abort` | logs an Error and aborts | logs an Error and aborts |

- **A program that ignores INFO goes on with outputs that were never set.** No compiler warns about
  that, as it does for the C names. If you can't check every INFO, use `abort`.
- **Test for the value before you read a negative INFO as "argument `-INFO` is illegal"**:
  `if (info == -1112735745)`.
- **A workspace query** (`lwork = -1`) leaves `work(1)` untouched, so check INFO before you read it.
- `xerbla` and `xerbla_array` count as routines without INFO: it is an input there.
- `on_missing=abort` aborts under either value, and so on every Gap.

Set it before the first call of a routine: one that has reported through INFO goes on doing so with
that provider. The setting exists on every platform, and matters where the Fortran names do.

```sh
BLASIUS_FORTRAN_UNSERVED=abort ./my_program      # fortran.unserved = "abort" in blasius.toml
```

In Fortran, with [the modules](API_FORTRAN.md#the-fortran-modules), it is
`call blasius_set_fortran_unserved(BLASIUS_FORTRAN_UNSERVED_ABORT)`. In C, C++ and Python:

```c
blasius_set_fortran_unserved(BLASIUS_FORTRAN_UNSERVED_ABORT);
```

```cpp
auto st = blasius::set_fortran_unserved(blasius::fortran_unserved::abort);
```

```pycon
>>> import blasius
>>> blasius.set_fortran_unserved(blasius.fortran_unserved.abort)
status.ok
```

## Parameter errors and Gaps through the Adapters

### Gaps through the Adapters

You need this only if you set a `baseline` that lacks part of the C interface, such as
`baseline=accelerate` or a netlib `liblapack` without `liblapacke`.

Such a Baseline provider can still serve Gaps, through [an
Adapter](CONFIGURATION.md#where-lapacke-and-cblas-come-from) over its Fortran routines. Its own
`lapacke` and `cblas` keys decide:

| Value | A Gap is served by |
|---|---|
| `native` | the baseline's own C routines only. If it has none, its Gaps are Unserved, and one Warning says so when it opens |
| `adapter` | the Adapter only |
| `auto` | per routine: the baseline's own, then the Adapter, else it is Unserved |

Every preset has `cblas=native`, so state `cblas=auto` or `cblas=adapter` on a baseline without
CBLAS. The coverage report names this route `baseline_adapter`.

**It needs a free pin slot.** The Adapter for a baseline takes one [pin
slot](API_C.md#adapter-routes-and-pin-slots) per width, for the life of the process, also after
another baseline replaces it. One slot holds both its LAPACKE and its CBLAS entries. The default of 2
slots covers one baseline and one provider you look up. With no free slot, or
`BLASIUS_ADAPTER_PIN_SLOTS=0`, the Gap is Unserved: a LAPACKE call returns the reserved `info`, and
**a CBLAS call aborts**. The coverage report does not check whether a slot is left.

A call served this way skips the per-thread re-apply of the thread count. The requested count is
applied once, when the baseline opens.

### Parameter errors through the CBLAS Adapter

The CBLAS Adapter checks only what it must to translate a call:

- **A bad enum argument** (layout, transpose, uplo, diag or side) is logged as an Error (event
  `xerbla`) with the routine and the argument's position, and the call returns without reaching the
  provider.
- **Everything else** follows the provider, as when it is called from Fortran. For a negative `n` or an
  `lda` that is too small, OpenBLAS reports it and returns, and **reference BLAS stops the
  process**.

## Known limitations

**Platforms**

- **macOS** is tested on one Intel Mac with macOS 15, and has not been run on Apple Silicon.
  [What it lacks](ADOPTING.md#10-macos): the drop-in libraries, oneMKL and AOCL, static link of a
  provider, and the `global` preload source.
- **Linux aarch64:** its tests have run under emulation (qemu) only, never on Arm hardware.
- **Windows** is untested. It has no preload source, no compat or override library and no Fortran
  names, and the header renames the routines with macros.

**What is not there**

- CBLAS and LAPACKE calls never run on a GPU. The separate, experimental
  [GPU library](GPU.md) serves three routines on NVIDIA GPUs. AMD and Intel GPUs are not supported yet.
- `cblas_xerbla` is not exported, because it takes a variable number of arguments.
- Sparse providers other than the built-in reference, oneMKL and AOCL-Sparse. Both vendor ones are
  experimental and opt-in, and AOCL-Sparse with 64-bit integers has been tested only through a
  stand-in library.

**Swaps**

- Calls already in flight finish on the old provider, and no function waits for them. Swaps of one
  width run one after another, and the last one wins. The two widths Swap independently.
- A call served by an Adapter reads the Active provider once, when it starts, and runs all of its
  parts on that provider.
- Every provider that a process has used stays loaded for the life of the process, with a table of
  about 38 KB per width. Memory grows with the number of distinct providers, not of Swaps. BLASius
  never closes one, because BLAS libraries start threads that outlive `dlclose`.

**Cost of a call**

- Dispatch costs a few nanoseconds per call, which matters only for very small calls.
  Measured on x86-64 (AMD Zen 3, one thread, OpenBLAS), `cblas_ddot` at n = 1 took 7.4 ns
  through BLASius and 4.5 ns called directly, so about 3 ns more. Most of it is the check of the
  calling thread's copy of the thread count.
- A CBLAS call through the Adapter costs more: at n = 1 about 14 ns more than a direct call of the
  provider's Fortran `ddot_` (17 ns against 3.5 ns), measured without that thread check, which adds about
  2 ns.
- `bench_stub_overhead` and `bench_adapter_path` in a test build measure both on your machine. A
  [looked-up pointer](API_C.md#lookups-from-c) skips dispatch.
