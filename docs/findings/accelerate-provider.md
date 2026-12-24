<!-- SPDX-License-Identifier: Apache-2.0 -->
# Apple Accelerate as a provider

## Question

What does Apple Accelerate expose as a provider on macOS arm64? How are its symbol families (legacy, `$NEWLAPACK`, `$NEWLAPACK$ILP64`) named and selected, can `dlsym` reach them, does it have LAPACKE, how much of BLASius's surface (142 CBLAS and 2483 LAPACKE names) does it cover, how are its threads controlled and from which macOS version, and which binding modes are possible?

## System

- No Apple hardware. Facts come from the macOS SDK headers and text-based stubs (`.tbd`) of SDKs 12.3, 13.3, 14.5, 15.5 and 26.5, read from a public mirror of the Xcode SDKs, filtered to the `arm64e-macos` target.
- Apple's release notes (macOS 13.3, Big Sur 11.0.1), Accelerate documentation and the `dlsym(3)`, `dlopen(3)` and `Accelerate(7)` man pages; Arm's AAPCS64; the NumPy and SciPy build code that selects Accelerate.

## Method

- **Exports.** For each SDK, listed the symbols exported by `vecLib.framework`'s `libBLAS.tbd` and `libLAPACK.tbd`, and the re-exports in `vecLib.tbd` and `Accelerate.tbd`. Counted the legacy `cblas_*`, the `cblas_*$NEWLAPACK`, the `cblas_*$NEWLAPACK$ILP64`, the legacy Fortran LAPACK (`x_`), any `LAPACKE*`, and `BLASSetThreading`/`BLASGetThreading`.
- **Selection.** Read `vecLib.h`, `lapack_version.h`, `lapack_types.h`, `cblas_new.h`, `blas_new.h`, `lapack.h`, the legacy `cblas.h`, `clapack.h` and `fortran_blas.h`, and `thread_api.h`.
- **Coverage.** Checked each base name in BLASius's generated CBLAS (142) and LAPACKE (2483) tables against each family's exports. A LAPACKE entry counted as covered when Accelerate exports its underlying Fortran routine (`LAPACKE_dgesv` and `LAPACKE_dgesv_work` both map to `dgesv`).
- **ABI.** Compared Accelerate's declared return and integer types with BLASius's generated signatures, against the AAPCS64 return rules.

## Results

### Three symbol families, side by side in the same dylibs

| SDK | legacy `cblas_*` | `cblas_*$NEWLAPACK` | `cblas_*$NEWLAPACK$ILP64` | legacy LAPACK `x_` | `LAPACKE*` | `BLAS{Set,Get}Threading` |
|---|---|---|---|---|---|---|
| 12.3 | 150 | 0 | 0 | 1472 | 0 | no |
| 13.3 | 150 | 148 | 148 | 1472 | 0 | no |
| 14.5 | 150 | 148 | 148 | 1472 | 0 | no |
| 15.5 | 152 | 148 | 148 | 1472 | 0 | **yes** |
| 26.5 | 152 | 164 | 164 | 1472 | 0 | yes |

The 16 extra names in 26.5 are undocumented `cblas_?{gemm,trsm}_spi*` entry points with no public declaration.

| Family | CBLAS | Fortran LAPACK | Integer | macOS |
|---|---|---|---|---|
| legacy | `cblas_dgemm` | `dgesv_` (LAPACK 3.2.1, f2c style; real BLAS functions return `double`) | `int` | deprecated since 13.3 |
| new LP64 | `cblas_dgemm$NEWLAPACK` | `dgesv$NEWLAPACK`, **no trailing underscore** | `int` | 13.3 and later |
| new ILP64 | `cblas_dgemm$NEWLAPACK$ILP64` | `dgesv$NEWLAPACK$ILP64` | `long` | 13.3 and later |

- **Selection is compile-time only.** Defining `ACCELERATE_NEW_LAPACK` (and `ACCELERATE_LAPACK_ILP64` for ILP64) makes the headers bind each C declaration to the suffixed symbol through an `__asm` label. The library has no run-time switch. NumPy and SciPy select it this way, with suffix `$NEWLAPACK` or `$NEWLAPACK$ILP64`, and refuse Accelerate below macOS 13.3.
- The new families follow LAPACK 3.9.1 from macOS 13.3, and LAPACK 3.12.0 from macOS 26. Some newer routines carry later availability (`dtrsyl3` 15.0, `dgedmd` 15.5).
- New-family Fortran routines take every argument by pointer, have no hidden string-length arguments, and return complex function results through a hidden first pointer.
- **`dlsym` reach.** The names are ordinary exports of `libBLAS.dylib` and `libLAPACK.dylib`, re-exported by `vecLib` and `Accelerate`. `dlsym` takes the C name without the leading underscore, so the string is `"cblas_dgemm$NEWLAPACK$ILP64"`.

### Coverage of BLASius's surface

| Surface | legacy | `$NEWLAPACK` | `$NEWLAPACK$ILP64` |
|---|---|---|---|
| CBLAS (142) | 142 | 142 | 142 |
| LAPACKE entries whose Fortran routine is exported (2483) | 1837 | **2381** | **2381** |
| LAPACKE symbols exported directly | 0 | 0 | 0 |

- Identical for SDKs 13.3, 15.5 and 26.5.
- The 102 entries missing from the new families are the XBLAS extra-precision drivers (`?{gb,ge,po,sy}rfsx`, `?{gb,ge,po,sy}svxx`, `?herfsx`, `?hesvxx`), the test-matrix generators (`?lagge`, `?lagsy`, `?latms`, `?laghe`) and `LAPACKE_{get,set}_nancheck`. Neither group is part of the default LAPACK build.
- The legacy family also lacks 272 routines added after LAPACK 3.2.1 (`*_2stage`, `*_rook`, `geqrt`, `gesvdx`, `potrf2`, `getrf2` and others).
- **No LAPACKE at all:** no `LAPACKE*` export and no `lapacke.h` in any SDK from 12.3 to 26.5.

### ABI differences from BLASius's generated signatures

- **`cblas_i?amax` returns `int` in the LP64 family** (`__LAPACK_int`; `CBLAS_INDEX` is `int` in the legacy API), where BLASius reads `size_t`. AAPCS64 leaves the upper bits of a narrower result unspecified, so the LP64 slot needs a 32-bit zero-extension. ILP64 returns `long` and is safe.
- ILP64 `long` and BLASius's ILP64 `long long` are both 64-bit on Darwin arm64. CBLAS enums stay `enum` under ILP64.
- LAPACK select callbacks return `__LAPACK_bool`, which is `long` under ILP64.
- Accelerate ignores a user `cblas_xerbla`; its error hook is `SetBLASParamErrorProc`, one symbol per family, and the default prints and calls `exit()`.

### Threads

| macOS | Control | Model |
|---|---|---|
| 15.0 and later | `BLASSetThreading(BLAS_THREADING_MULTI_THREADED \| BLAS_THREADING_SINGLE_THREADED)`, `BLASGetThreading()` in `<vecLib/thread_api.h>`; returns -1 where unsupported | two states, **no count**; "per thread, saved in a thread local variable"; unsuffixed, so one per process for both widths |
| earlier | `VECLIB_MAXIMUM_THREADS`, read before the first Accelerate call and possibly cached | environment only |

A `dlsym` for `BLASSetThreading` returning NULL is the feature test.

### Binding modes

- **No static library.** The SDK ships only `.tbd` stubs, and since Big Sur 11.0.1 the system dylibs exist only in the dyld shared cache. Apple says to test for presence with `dlopen`, never with `stat`.
- **Link time:** `-framework Accelerate`; `libBLAS.tbd` and `libLAPACK.tbd` carry no `allowable-clients` restriction. Binding the new families needs the macros and a deployment target of 13.3 or later.
- **Run time:** `dlopen` of `/System/Library/Frameworks/Accelerate.framework/Accelerate`, or of the `libBLAS.dylib` and `libLAPACK.dylib` paths inside `vecLib.framework`, then `dlsym` of the suffixed name. `RTLD_LOCAL` keeps the names reachable only through the handle.

## Conclusion

Accelerate fits the preset mangling with prefix `""` and suffix `$NEWLAPACK` or `$NEWLAPACK$ILP64` for CBLAS, but its new Fortran LAPACK drops the trailing underscore, so Fortran names need their own rule. It covers all 142 CBLAS routines in every family, and the new families carry the Fortran routine behind 2381 of BLASius's 2483 LAPACKE entries, missing only the XBLAS and test-matrix groups. It has no LAPACKE, so BLASius can serve LAPACKE from Accelerate only through a LAPACKE layer of its own over `<routine>$NEWLAPACK[$ILP64]`, which converts layouts and allocates workspace. Only the new families are worth targeting, which means macOS 13.3 or later. Thread control is two-state, per thread and macOS 15 or later only, which differs from a process-wide count. Binding is dynamic only, probed with `dlopen`. The LP64 `i?amax` result needs zero-extension.

## Limits

- **No Apple hardware.** Every result rests on SDK stubs, headers and the `dlsym(3)` contract. [macOS arm64 smoke test of provider assumptions](macos-arm64-smoke.md) later checked the names with standalone probes (no BLASius code) on GitHub-hosted `macos-15` and `macos-26` arm64 runners, which are virtual machines on Apple M1 with SIP disabled. BLASius itself has since run on Accelerate on an Intel Mac (macOS 15.8.5), not on Apple Silicon.
- Whether `BLASSetThreading` also governs the legacy interface is not stated by the header and was not checked.
- Interposition and two-level namespaces were not studied here (see [Overriding symbols on macOS](macos-dyld-override.md)).
- The `Accelerate(7)` man page is dated 2007, so its statement about `VECLIB_MAXIMUM_THREADS` is lower trust on current behaviour.

## Used by

- [ADR 0007: default search is baseline-first, and `auto` is an opt-in](../adr/0007-default-search-is-baseline-first-with-auto-opt-in.md), for the `accelerate` preset (macOS 15 or later, `$NEWLAPACK` suffixes, probed with `dlopen`)
- [ADR 0008: a Gap is served by the Baseline provider](../adr/0008-a-gap-is-served-by-the-baseline-provider.md), for the LAPACKE Adapter over Accelerate's Fortran LAPACK
- [ADR 0010: v1 exports no Fortran-style names](../adr/0010-v1-exports-no-fortran-style-names.md), for the missing underscore
- [ADR 0012: the CBLAS Adapter is generated C++ built from upstream netlib definitions](../adr/0012-cblas-adapter-generated-cpp-from-upstream-netlib.md), for f2c-style returns in the legacy BLAS
- [Usage: thread control](../CONFIGURATION.md#thread-control), for the two-state, per-thread mapping
