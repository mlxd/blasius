---
status: superseded by ADR 0014
---

# v1 exports no Fortran-style names

_Superseded by [ADR 0014](0014-fortran-names-are-entry-points-on-the-dense-surface.md): `libblasius` now exports prefixed Fortran-style names, and opt-in archives carry the plain ones._

v1 stays C-only. BLASius exports no Fortran-style BLAS or LAPACK names (`dgemm_`, `cheev_` and their suffixed forms). A Consumer that calls Fortran routines moves to LAPACKE; in particular, a Consumer that calls Fortran `?heev` through `dlsym` moves to `LAPACKE_?heev_work`. A Fortran surface is wanted later, and it is not part of v1.

**Why**

- **The binding patterns need only C names.** Two Consumer patterns were audited. A natively linked C++ kernels library (the linked pattern) calls 4 CBLAS routines (`cblas_?trsm`) and 40 high-level LAPACKE routines, LP64, through its own prototypes. A Python wheel's extension that opens its provider at run time (the loaded pattern) calls only Fortran `cheev_` and `zheev_`, fetched by `dlsym` under a provider's mangled names. Adopting BLASius already changes the loaded pattern: it drops its own provider `dlopen` and links `libblasius` dynamically (ADR 0005), so a Fortran shim would not spare it a change.
- **The replacement already exists.** `LAPACKE_cheev_work` and `LAPACKE_zheev_work` are in the LAPACKE table.
- **C names carry none of the hazards below.** LAPACK internals call Fortran names, not `LAPACKE_*`.

**Migration.** The recommended target for a `?heev_` caller is `LAPACKE_?heev_work` with `LAPACK_COL_MAJOR`, because it keeps the existing `lwork = -1` workspace query, the caller's own workspace buffers and its column-major layout. The high-level `LAPACKE_?heev` also works, allocating the workspace itself. A Consumer that keeps looking routines up with `dlsym` on `libblasius` asks for the exported name, `blasius_LAPACKE_?heev_work` (ADR 0002). `docs/ADOPTING.md` walks through the move.

**Export list.** Nothing is added for Fortran. The Fortran calls BLASius itself makes into providers belong to the Adapters (ADR 0008, ADR 0012), not to the exported surface.

## Considered options

- **A `cheev_`/`zheev_` shim.** It needs a second resolver route and hidden-length handling, for no real saving: the loaded pattern changes anyway.
- **A full dual-width Fortran surface.** About 4,000 extra stubs on top of the 5250 C stubs, plus the hazards below. Neither audited pattern needs it.
- **Prefixed Fortran names such as `blasius_cheev_`.** They carry no capture risk, but v1 would take on hidden string lengths and complex-return conventions for about the same Consumer change as moving to LAPACKE.

## Consequences

- **Gives up in v1:** Fortran programs, and anything compiled against `dgemm_`-style names, can't use BLASius without changes. It isn't a drop-in `-lblas` or `-llapack`. Fortran routines with no LAPACKE wrapper can't be reached; neither audited pattern needs one.
- **Hazards that a Fortran surface would have to handle:**
  - Symbol mangling: suffix placement isn't uniform across providers (`dgemm_64_`), and Accelerate's new LAPACK drops the trailing underscore.
  - Hidden lengths and complex returns: callers may omit hidden `size_t` string lengths, and complex returns differ between gfortran and f2c conventions.
  - Provider-internal calls: plain-named exports capture them. A counting stand-in linked ahead of system OpenBLAS received 211 inner calls during one `zheev_` at n = 200 (one plain-named OpenBLAS on x86_64, without BLASius itself).
- A Fortran surface, when added, needs both prefixed names and opt-in plain names, as the C surface has (ADR 0002).

Evidence: [Consumer call-shape patterns](../findings/consumer-call-patterns.md), [Exported names: plain or prefixed](../findings/exported-names.md), [Apple Accelerate as a provider](../findings/accelerate-provider.md).
