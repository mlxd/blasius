---
status: accepted
---

# The CBLAS Adapter is generated C++ built from upstream netlib definitions

A provider that exports only Fortran-style BLAS (`dgemm_`, `zdotc_`; no `cblas_*`) serves the CBLAS Surface through a **CBLAS Adapter**, chosen per provider with `cblas = auto | native | adapter`, mirroring `lapacke=`. Unlike the LAPACKE Adapter, which compiles netlib's C wrappers, the CBLAS Adapter's wrappers are **C++ emitted by a generator** (`tools/gen_cblas_adapter.py`), templated on index width and Fortran return convention. The generator reads the upstream definitions: LAPACK 3.12.1's `CBLAS/include/cblas.h`, `cblas_f77.h`, the `CBLAS/src/*sub.f` helpers and the `CBLAS/src` wrappers. They come from the release pinned in `ext/ref-lapack.pin`, are not copied into this repository, and are used as input only; they are never compiled into `libblasius`.

## Why

- **Netlib's CBLAS can't be compiled as it stands.**
  - Every call writes the process-wide globals `RowMajorStrg` and `CBLAS_CallFromC`, which `cblas_xerbla` reads to renumber arguments. Concurrent callers race on them, and BLASius must stay clean under TSan.
  - Its Fortran prototypes omit the hidden string lengths, the gfortran tail-call hazard the LAPACKE Adapter avoids by always passing them.
  - Its function results go through Fortran helpers (`zdotcsub.f` and others) that need a Fortran compiler and take that compiler's return convention.
- **The wrappers are thin.** Each one maps enums to characters, perhaps swaps operands for row-major, and makes one Fortran call. Owning 142 of them costs little, whereas LAPACKE's roughly 2,500 carry NaN checks, transposes and workspace logic that BLASius does not want to own.
- **C++ templates replace the macro layer.** Width and return convention are template parameters chosen with `if constexpr`. Hidden lengths sit in typed Fortran function-pointer signatures, so the compiler checks them. Names have internal linkage in a namespace, so no rename header is needed. Without globals the wrappers are thread-safe by construction.
- **Upstream stays the source of truth.**
  - C signatures come from `cblas.h` and are cross-checked against BLASius's CBLAS table; the upstream routines the Surface doesn't carry are listed in the generator, and the list is checked both ways.
  - Fortran prototypes come from `cblas_f77.h`: every `FCHAR` gains a hidden length, and `FINT` follows the width.
  - Function return types come from the `*sub.f` helpers.
  - Row-major rules are extracted from each wrapper's `RowMajor` branch and matched against a small set of known patterns. A wrapper that matches none fails generation, so a refresh that changes upstream behaviour stops the regeneration instead of drifting silently.

## Consequences

- **A Fortran return convention per provider.** `fortran_returns = gnu | intel | f2c`, default `gnu`, is a Provider spec field and a preset fact, never probed: a wrong guess on a complex function shifts every argument. It applies to both Adapters: under `f2c` the LAPACKE Adapter's thunks for REAL-valued functions (`?lange`, `?lamch`, …) read a `double`.
- **One Fortran table per (provider, width)** covers both BLAS and LAPACK names and has one per-thread binding. CBLAS composite and pinned entries behave like LAPACKE's and share the pinned-entry pool (ADR 0005). Slot identity is (resolved path, Fortran Symbol mangling, Fortran return convention, width).
- **Row-major** uses netlib's operand and transpose swaps, plus O(n) conjugated vector copies for the Hermitian and ConjTrans routines. No CBLAS routine is a row-major-only Gap.
- **Errors.** Bad enum arguments are logged at Error through the BLASius logger, numbered as the CBLAS call sees them, and the call returns. Errors caught by the provider's own `xerbla_` follow the provider: reference BLAS `STOP`s the process. This is documented, not pre-validated.
- **A Fortran-BLAS-only Baseline provider** serves CBLAS Gaps through its pinned slot (coverage route `baseline_adapter`). With a full pool, or `BLASIUS_ADAPTER_PIN_SLOTS=0`, those Gaps are Unserved, and an Unserved CBLAS routine logs and aborts (ADR 0008).
- **Build.** `BLASIUS_FORTRAN_ADAPTERS` (default ON) builds both Adapters. The build runs the generator when it configures; the output is not committed, and a test checks that it is deterministic. Netlib's `CBLAS/testing` suite comes from the same release and runs against the Adapter (Fortran for tests only), alongside parity tests against a native CBLAS.
- **Sources.** A build downloads Reference-LAPACK and checks its SHA-256 against `ext/ref-lapack.pin`; `BLASIUS_LAPACK_SRC` gives it a local copy instead. With `BLASIUS_FORTRAN_ADAPTERS=OFF` nothing is downloaded. There is no option for another version, because the committed Fortran name table and the known wrapper patterns are those of this one.
- **Refresh** means changing `ext/ref-lapack.pin` and rerunning the generators that read it (`docs/DEVELOPMENT.md`, "Reference-LAPACK").

## Considered options

- **Compile netlib's CBLAS C, renamed and patched through macros** (as LAPACKE is). The upstream files stay byte-identical, but making the globals thread-local and adding hidden lengths at call sites without editing the files needs declaration tricks and per-routine function-like macros: brittle and hard to read.
- **Generator-transformed C copies of netlib's wrappers.** No macro tricks, but text edits on C source break when upstream reformats, and the result is still C with hand-managed widths.
- **Hand-written wrappers with a hand row-major table.** With no upstream input, a refresh can't reveal drift, and the row-major mappings would rest on BLASius's reading alone.
- **`fortran_returns` of `gnu` only, or `gnu | intel`.** Smaller, but f2c-built libraries (g77, CLAPACK, Accelerate's legacy BLAS) would return wrong REAL and complex results through either Adapter.

Evidence: [Apple Accelerate as a provider](../findings/accelerate-provider.md), for the f2c-style returns of Accelerate's legacy BLAS.
