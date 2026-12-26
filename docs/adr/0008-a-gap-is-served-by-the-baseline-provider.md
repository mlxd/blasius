---
status: accepted
---

# A Gap is served by the Baseline provider

A **Gap** is a routine in a Surface that the Active provider can't serve, either natively or through an Adapter. Calls to a Gap go to the Baseline provider for the **same Surface and index width**, one routine at a time. ADR 0015 applies the same rule to sparse operations; the opt-out below covers both Surfaces, and the rest of this record is about the dense one. The GPU library is the exception: a Gap there returns a status, because the Baseline provider would have to copy the data to the host (ADR 0019).

- **Scope of the fallback.** It never crosses to the other width or another Surface, and never chains through vendor providers. Each call runs entirely on one provider.
- **Lazy.** The Baseline provider is opened on the first Gap hit, never eagerly (unless `load = eager`, ADR 0005), so a second thread pool exists only once a Gap has actually been hit.
- **Zero overhead when no Gap is hit.** The fallback is decided once, when a symbol-table entry is resolved: the entry gets the Baseline provider's pointer. The hot path has the same load-and-call shape, with no extra branch. The fallback pointer lives in the Active provider's immutable symbol table (ADR 0009), so swapping back keeps it.
- **Logging.** On the first fallback, BLASius logs once per routine per (Active provider, width) at Warning, naming the routine, the Active provider and the Baseline provider. Nothing is logged on later calls.
- **Opt-out.** One process-wide field, `on_missing = baseline | abort`, settable from every configuration source with the normal precedence. The default is `baseline`. `abort` logs and aborts at call time, for Gap hits and Unserved calls alike, and also turns an unavailable named provider into a hard failure (ADR 0007). There is no fail-at-load mode; a Consumer that wants one runs the coverage query after a Swap.
- **Sparse has a choice of its own.** `sparse.on_missing = baseline | abort | status` overrides `on_missing` on the sparse Surface, whichever source set either; unset, sparse follows `on_missing`. `status` exists only there: a sparse call returns a status, a CBLAS call has none to return (ADR 0015).

## Unserved routines

If the routine is missing from both providers, or the Active provider *is* the Baseline provider, the routine is Unserved.

- A LAPACKE routine that returns `lapack_int` returns `BLASIUS_LAPACK_INFO_UNSERVED` instead of aborting. It reads and writes no argument, and logs at Error once per routine, width and provider pair, naming both providers. A typed per-routine stub in the symbol-table entry keeps later calls a plain call.
- The value comes from a band BLASius reserves: the 64K values below `BLASIUS_LAPACK_INFO_BASE = -0x42530000` (`'B''S'`), an additive `blasius_lapack_info` enum, decoded by `blasius_lapack_info_is_blasius` and `blasius_lapack_info_status` onto `blasius_status`, and classified by `blasius_lapack_info_classify` (ADR 0005). The band sits far from netlib's `-1010`/`-1011`, so that neither netlib nor a netlib-derived vendor LAPACKE can collide with it.
- A Fortran LAPACK routine with an INFO argument (ADR 0014) sets it to the same value and returns. It reads and writes no other argument, and logs as a LAPACKE one does. `fortran.unserved = info | abort` decides, from every configuration source with the normal precedence; the default is `info`, and `abort` logs and aborts. The stub in the symbol-table entry is chosen when the entry is resolved, so a served call costs nothing extra, and a later change of the field reaches only entries not resolved yet, as for `on_missing`.
- A routine with no `info` channel (CBLAS, the float-returning LAPACKE entries, a Fortran routine without an output INFO) still logs and calls `abort()`, naming the configuration to change. The Shipped baseline never leaves such a CBLAS or LAPACKE routine Unserved.
- `on_missing=abort` aborts on every Unserved call too, whatever `fortran.unserved` says.
- Unserved routines stay exported; coverage reports their route as `unserved`.
- Routines such as XBLAS are Unserved on every platform, because the Shipped baseline lacks them too (ADR 0006). They all return `info`, so they return `BLASIUS_LAPACK_INFO_UNSERVED` rather than abort.

## Adapters, and Gaps through an Adapter on the baseline

**A missing native surface is not a Gap when an Adapter covers it.** Accelerate has no LAPACKE. It is served by the **LAPACKE Adapter**: netlib-style LAPACKE C, compiled into `libblasius` at build time, over the provider's Fortran-style LAPACK (`<routine>$NEWLAPACK[$ILP64]`). Accelerate keeps all the compute, and the Adapter adds negligible per-call cost for column-major calls. Only the 102 entries Accelerate's Fortran LAPACK lacks (the XBLAS drivers, the test-matrix generators and `LAPACKE_{get,set}_nancheck`) are Gaps. The CBLAS counterpart holds: a provider that has Fortran BLAS but no `cblas_*` (a reference `libblas`, Fortran-only vendor builds) is served per routine by the CBLAS Adapter (ADR 0012), and only the routines whose Fortran BLAS it lacks are Gaps. Each provider's `lapacke = auto | native | adapter` and `cblas = auto | native | adapter` fields decide: `native` uses only the provider's own C interface, `adapter` only the Adapter, and `auto` tries the native routine, then the Adapter. Providers with a native interface (OpenBLAS, MKL, AOCL, ArmPL) don't use the Adapter; every preset is `cblas = native`, and `accelerate` is `lapacke = auto`.

A provider that serves no CBLAS at all is not refused, and nor is one that serves no LAPACKE (not even under `on_missing=abort`, where each Gap then aborts at its call): its Swap logs one Warning naming the provider, the Slot and the Baseline provider the Gaps go to.

**A Gap through the Adapter on the baseline.** A LAPACKE Gap whose Baseline provider has Fortran LAPACK but no native LAPACKE, and a CBLAS Gap whose Baseline provider has Fortran BLAS but no native CBLAS, are served by a **pinned Adapter entry** (ADR 0005) for the baseline's slot, not by a composite entry, which would run on the Active provider.

- The baseline's own `lapacke` and `cblas` fields decide, with the rules of any provider: `native` serves only its own interface (one Warning at baseline open if it has none), `adapter` serves only a pinned entry, and `auto` tries, per routine, the native routine, then a pin, then Unserved.
- The slot's identity is (resolved library path, Fortran Symbol mangling, Fortran return convention, width), and it lives for the process, so a retired baseline (`baseline=` changed after resolution) keeps its entries on its own table.
- Baseline slots come from the same pool as lookup pins, with none reserved. When the pool is full the Gap is Unserved, and the pool's one Warning per process names the Baseline provider. One slot holds both Surfaces' entries of a baseline, and an Unserved CBLAS routine (no `info` return) logs and aborts, so a Fortran-BLAS-only baseline needs a free slot per width.
- Coverage reports the route as `baseline_adapter`, apart from `gap_baseline`, so a spent pin is visible. The report does not check the pool, so a full pool still shows `baseline_adapter` until a call finds it Unserved. The first-use Gap Warning names the Adapter.

## Threads and coverage

- **Thread endpoint.** The process-wide requested thread count is applied to the gap-filling baseline before its first use, through the same prepare step as Swap. `blasius_get_num_threads` returns BLASius's requested count and asks no provider. A Gap call through a stub gets the per-thread re-apply for the open Baseline provider as well as the Active one (an OpenMP-served Baseline provider needs it). A Gap call through a baseline pin skips the re-apply, as a pinned lookup does, and the count is applied once, at baseline prepare. Oversubscription from concurrent Gap and non-Gap calls is documented, not mitigated.
- **Coverage visibility.** The C and Python APIs report, on demand, per Surface and width, the Active provider's Gaps and where each one goes (`blasius_get_coverage`). It probes every routine name (about 2625 `dlsym` calls, a few ms) and doesn't run during a Swap. A per-routine query reports which provider serves a given routine on a given width.

## Considered options

- **Fail at call time (log and abort) by default.** A process dies on a routine the Active provider lacks even when the Baseline provider has it. It remains available as `on_missing=abort`.
- **For an Unserved routine: abort, or return garbage or NaN** (libblastrampoline's default handler returns garbage). Aborting kills a Python interpreter on routines the Shipped baseline never serves. Garbage or NaN silently corrupts results; a NaN from `?lamch` poisons every tolerance computed from it.
- **A reserved `info` value next to netlib's** (`-1012`, `-1100`). A future netlib or vendor code could collide with it.
- **Fail at load with a coverage report.** A provider missing one rarely used routine would be unusable for everything; the on-demand coverage query gives the same information without refusing.
- **Fall back through other vendor providers, or across widths.** A call would then be split across providers, and mixing providers costs two thread pools and oversubscription.
- **Open the Baseline provider eagerly.** It would add a thread pool whether or not a Gap is ever hit.
- **A per-call check for a missing routine.** The resolve-time pointer gives the same result with no extra branch.
- **A composite entry for an Adapter-served Gap.** It reads the Active table, so the call would run on the Active provider, which is the one that lacks the routine.

- **For an Unserved Fortran routine with INFO: always abort.** An ignored INFO could then not hide the failure, but the same LAPACK routine would abort by one name and report by the other, and an abort takes a whole Python interpreter down. `fortran.unserved=abort` keeps this for a program that wants it.

## Consequences

- A caller that ignores `info`, or INFO in Fortran, goes on with outputs that were never set, and one that reads any negative value as "argument `-info` is illegal" reports the wrong cause. The logged Error is what remains. The C declarations are must-use; Fortran has no such warning.
- Calls to a Gap run on a second provider, with its own thread pool.
- Row-major LAPACKE calls through the Adapter pay the standard LAPACKE transpose copy, O(n²) data and an extra n² buffer, as every netlib-derived LAPACKE does. The configuration field `row_major = exact | fast` names the policy for these calls (`exact`: the copy, as reference LAPACKE; `fast`: routes that agree up to rounding); both values currently serve row-major calls through the copy. Measured on OpenBLAS at n = 200, in-place transposition gives bitwise-identical results for every square routine with no allocation, and algebraic re-expressions (`potrf` through the opposite triangle, `geqrf` through `gelqf`, solvers through a right-side `trsm`) remove the O(n²) pass entirely; the copy-free routes for `gesdd` and the `syevd`/`heevd` `uplo` flip change vector signs or phases. Standalone probes on a GitHub-hosted macOS arm64 runner found the same on Accelerate.

Evidence: [Row-major LAPACKE without transposition](../findings/row-major-lapacke.md), [Apple Accelerate as a provider](../findings/accelerate-provider.md), [Prior art: libblastrampoline and threadpoolctl](../findings/blas-dispatch-prior-art.md).
