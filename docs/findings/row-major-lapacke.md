<!-- SPDX-License-Identifier: Apache-2.0 -->
# Row-major LAPACKE without transposition

## Question

Netlib LAPACKE serves `LAPACK_ROW_MAJOR` by copying every matrix argument into a column-major temporary, calling Fortran LAPACK, and copying the results back: a `malloc` and an O(n²) copy per call. For which LAPACKE routines can a row-major call instead be served as a column-major call on the transposed problem? For each routine family: what is the re-expression and its exact conditions (conjugation for Hermitian matrices, the layout of a multi-column right-hand side), which routines does it cover, how close is its output to netlib's, and where is the copy unavoidable? The 40 high-level routines of the linked call pattern ([Consumer call-shape patterns](consumer-call-patterns.md)) come first.

## System

- x86_64 Linux, AMD Zen 3, 8 physical cores. GCC 16.2.
- OpenBLAS 0.3.34 (`DYNAMIC_ARCH`, OpenMP build, Zen kernels), with its bundled netlib LAPACKE as the reference; `OPENBLAS_NUM_THREADS=1`.
- Source read: Reference-LAPACK at commit `472b3a0` (its `LAPACKE/src`, `SRC` and `CBLAS/src`), OpenBLAS at commit `9d78ff8` (`lapack-netlib/LAPACKE/src` and `interface/lapack`), and Intel's oneMKL documentation on matrix layout for LAPACK routines.
- The same checks on Accelerate's `$NEWLAPACK` LAPACK are in [macOS arm64 smoke test of provider assumptions](macos-arm64-smoke.md).

## Method

- **Reading.** Every row-major branch of netlib's `LAPACKE_*_work` functions, counted by a script: which transpose their arguments and which already re-express the call. For each family, the Fortran routines that could serve the transposed problem, and the LAPACK documentation of each output's shape.
- **Checker.** A C program that, per routine, runs the reference, netlib `LAPACKE_x(LAPACK_ROW_MAJOR, …)`, and the trick, a direct Fortran call on the caller's row-major buffer with the re-expressed arguments, on copies of the same input. It reports the largest absolute difference over each output and whether the outputs are bit-identical (`memcmp`). Eigen- and singular vectors are also compared up to sign (real) or phase (complex), counting the vectors that differ.
- **The in-place path.** For square matrices: transpose the buffer in place (a plain transpose, no conjugation, as netlib's `LAPACKE_zhe_trans` does), make the same Fortran call netlib makes, and transpose back, including the square output matrices `VL`, `VR` and `VS`.
- **Inputs.** Entries uniform in [-1, 1) from a fixed-seed xorshift generator, with independent real and imaginary parts for complex. Positive-definite inputs are `G·Gᵀ + n·I` (`G·Gᴴ + n·I`). Precisions d and z; n = 200, plus 237×200 and 200×237 for the rectangular routines; `lda = n + 5` for the padded `getrf` case; `nrhs = 7` for the solvers. The bitwise results were repeated multi-threaded at n = 300.

## Results

### Parity levels

- **Bitwise**: exactly the same bits as netlib row-major on the same provider.
- **Exact-arithmetic**: in exact arithmetic the trick computes what netlib computes; only rounding differs, by a few ulp.
- **Gauge**: a valid answer under LAPACK's contract. The unique quantities (σ, λ) agree to rounding; vectors may differ from netlib by a sign or a phase, and eigenvalues may come out in another order.

The key identity: a row-major `m×n` buffer with leading dimension `lda`, read column-major, is `Aᵀ` (`n×m`, same `lda`). If `A` is Hermitian, `Aᵀ = conj(A)`.

### Per family

| Family (s/d/c/z) | Copy-free re-expression | Parity | Without a malloc | Copy unavoidable? |
|---|---|---|---|---|
| `?potrf` | `?potrf` with **flipped `uplo`** on the buffer. **No conjugation**, even for complex: the two conjugations cancel | Exact-arithmetic | In-place transpose (bitwise) | No |
| `?geqrf` | **`?gelqf(M=n, N=m)`** on the buffer. Complex: then `tau ← conj(tau)` | Exact-arithmetic | n/a (rectangular) | No |
| `?orgqr`/`?ungqr` | **`?orglq`/`?unglq(M=n, N=m, K=k)`** on the buffer. Complex: pass `conj(tau)` in a k-element temporary, since `tau` is `const` | Exact-arithmetic | n/a | No |
| `?gesdd` | **`?gesdd(jobz, M=n, N=m)`** with **U and VT swapped** (`U:=vt`, `ldu:=ldvt`, `VT:=u`, `ldvt:=ldu`). No conjugation. Valid for `jobz` N, S and A, and for O only when `m≠n` | Gauge | none for rectangular `A` | Yes, if sign parity is required |
| `?syevd`/`?heevd` | `jobz='N'`: **flip `uplo`**, copy-free. `jobz='V'`: flipping returns the eigenvectors as rows (conjugated, for complex), which still need a transpose and differ in gauge | N: exact-arithmetic. V: gauge | In-place transpose, same `uplo` (**bitwise**) | No |
| `?getrf` | **None.** On the buffer it factors `Aᵀ`, which is column pivoting of `A`: different factors and `ipiv` | — | In-place transpose when `m==n` (**bitwise**, any `lda ≥ n`) | Yes when `m≠n` |
| `?geev` | **None.** `Aᵀ` has the same spectrum, but the eigenvalue order differs and left and right vectors swap | — | In-place on `A`, `VL`, `VR` (**bitwise**) | No |
| `?gees` | **None.** The Schur form of `Aᵀ` transposes to a *lower* quasi-triangular `T` | — | In-place on `A`, `VS` (**bitwise**) | No |
| `?gehrd` | **None.** The Hessenberg form transposes to *lower* Hessenberg | — | In-place (**bitwise**) | No |
| `?sytrd`/`?hetrd` | **None.** Flipping `uplo` runs the other reduction: a different `T` and an `uplo`-specific reflector layout | — | In-place (**bitwise**) | No |

For the 40 routines of the linked call pattern: 12 (`potrf`, `geqrf`, `orgqr`/`ungqr`) are copy-free at exact-arithmetic parity; 4 (`gesdd`) are copy-free only at gauge parity; 4 (`syevd`/`heevd`) are copy-free for `jobz='N'` and malloc-free and bitwise through in-place transposition for `jobz='V'`; the other 20 (`getrf`, `geev`, `gees`, `gehrd`, `sytrd`/`hetrd`) have no algebraic re-expression but, being square, run malloc-free and bitwise through in-place transposition. Rectangular `getrf` keeps the copy.

### Measured (n = 200 unless noted, OpenBLAS)

| Check | Largest difference from netlib |
|---|---|
| `dpotrf`, `zpotrf`, `uplo` flipped, whole buffer including the untouched triangle | 1.8e-15 to 3.6e-15; not bitwise (OpenBLAS uses different kernels for U and L) |
| `dgeqrf` through `dgelqf`, all three shapes, A and tau | 8.9e-16 to 1.7e-14 |
| `zgeqrf` through `zgelqf` | A to 2.3e-14; tau **0.44 to 1.3 raw**, 8.2e-16 to 2.0e-14 after `conj(tau)` |
| `dorgqr` through `dorglq` | 2.2e-16 to 2.4e-16 |
| `zungqr` through `zunglq` | **0.18** with `tau` unchanged, 2.6e-16 to 4.7e-16 with `conj(tau)` |
| `dsyevd`/`zheevd` `jobz='N'`, `uplo` flipped | λ 7.8e-14 to 1.5e-13 |
| `dsyevd` `jobz='V'`, `uplo` flipped then transposed | λ to 1.2e-14; 93 to 101 of 200 vectors change sign. `zheevd`: all 200 change phase |
| `dgesdd` and `zgesdd`, U and VT swapped | σ 2.1e-14 to 5.5e-14; 39 to 151 of 200 vectors change sign or phase |
| `dgesdd` `jobz='O'`, `m==n` | **roles swapped**: Fortran puts `U′` (row-major `VT`) into `A` where netlib puts `U` |
| `dgetrf` on the buffer | factors differ by up to 24, `ipiv` differs |
| `dsytrd` `uplo` flipped | `d` differs by 3 to 4 |
| `dgeev` on the buffer | eigenvalue order differs |
| In-place path: `dgetrf` (including `lda = 205`, padding preserved), `dgeev` (A, w, VR), `dgees` (T, VS, w), `dgehrd`, `dsytrd` (both `uplo`), `dsyevd`/`zheevd` (both `jobz`, both `uplo`) | **0, bitwise** |

### Why the re-expressions hold

- **`potrf`, Hermitian.** Read column-major the buffer is `conj(A)`; `zpotrf('U')` gives `conj(A) = UᴴU`, so `A = (Uᵀ)(Uᵀ)ᴴ` and `L = Uᵀ`, which is what the column-major `U` reads as row-major.
- **`geqrf`.** `?gelqf` on `B = Aᵀ` gives `B = LQ`, so `A = QᵀLᵀ`, a QR factorization of `A`. Its unblocked kernel runs `?larfg` on row `i` of `B`, column `i` of `A`, so the Householder vectors and `tau` match `?geqr2`'s, and `R = Lᵀ` lands in the row-major upper triangle with the vectors below it. For complex, `?gelq2` conjugates each row before `?larfg` and stores `conj(v)`, so `tau` comes out conjugated. The workspace query must target `?gelqf`.
- **`orgqr`/`ungqr`.** `?orglq` generates the first rows of `(H₁…Hₖ)ᵀ = Qᵀ`, which reads row-major as `Q`. For complex, the stored row holds `v`, which `?unglq` treats as `conj(v′)`, so `τ′ = conj(τ)`. Each LAPACKE entry point must match netlib on its own, so both conjugation fixes apply even though a `geqrf → orgqr` chain would cancel them.
- **`gesdd`.** `Aᵀ = U′ΣV′ᵀ` gives `A = V′ΣU′ᵀ`; the caller's `VT` read column-major is `U′` and the caller's `U` is `V′ᵀ`. For complex, `U′ = conj(V)`, which is exactly the caller's `Vᴴ` read column-major. The vectors differ because `gesdd(Aᵀ)` takes another internal path, such as lower bidiagonalisation when `m<n`.
- **No re-expression** exists for `getrf` (LAPACK has no routine that turns column pivoting into `A = PLU` with row pivots), `gees` and `gehrd` (the transposed forms are lower), `sytrd`/`hetrd` (the reflector representation is `uplo`-specific) and `geev` (order and vector roles change).

### Solvers with a multi-column right-hand side

Not in the linked call pattern; relevant to a general LAPACKE Adapter.

- A row-major `B` (`n×nrhs`, `ldb ≥ nrhs`) read column-major is `Bᵀ` (`nrhs×n`). Fortran `?getrs`, `?potrs` and `?trtrs` solve on the left only, so they can take the buffer directly only when `nrhs == 1 && ldb == 1`.
- Their bodies are thin: `?getrs` is `?laswp` plus two left-side `?trsm`, `?potrs` two `?trsm`, `?trtrs` a zero-diagonal check plus one `?trsm`. So an Adapter can call a **right-side `?trsm`** on `Bᵀ`: `op(A)·X = B` ⇔ `Xᵀ·op(A)ᵀ = Bᵀ`. The buffer of `A` read column-major is `Aᵀ`, so `op(A)ᵀ` is that buffer for `N` and its transpose for `T`, with `uplo` flipped. Complex `trans='C'` maps to right-side `'C'`, which a left-side LAPACK call can't express. This is the remapping reference CBLAS uses for row-major `cblas_?trsm`.
- Measured, n = 200, `nrhs = 7`: `dgetrs` `N` 6.6e-14 and `T` 4.4e-14; `ztrtrs` `L`/`C` 1.7e-18. Row swaps of a row-major `B` are contiguous `?swap`s. Exact-arithmetic parity, not bitwise.

### Prior art

- **Reference LAPACKE** transposes in **1190 of 1218** row-major `_work` branches. The other 28 already serve the transposed problem: the norms `?lange`, `?langb` and `?lantr` (the `1` and `I` norms swap, `m`/`n` swap, and `?lantr` flips `uplo`), `?lacpy` (`uplo` flipped, `m`/`n` swapped), and the CS-decomposition family `?orcsd`/`?uncsd`, `?orbdb`/`?unbdb` and `?bbcsd`, whose Fortran routines take their own `TRANS` argument. None of the linked call pattern's routines is among them. For `jobz='V'`, `dsyevd` copies back the whole square; for `jobz='N'` and for `dsytrd`, only the triangle.
- **The high-level wrappers allocate twice.** Besides the transpose temporaries, they `malloc` `work` and `iwork` after a workspace query. Re-expression removes only the transpose temporaries and copies.
- **Reference CBLAS** serves `CblasRowMajor` with no copies by remapping arguments, for example `cblas_dtrsm` swaps `Side`, `Uplo` and `M`/`N`. BLAS is closed under transposition; LAPACK factorizations are not, because each output has a fixed shape (row pivots, upper `R`, upper Hessenberg `H`, an `uplo`-specific reflector order).
- **OpenBLAS's** `lapack-netlib/LAPACKE` is the reference source, with version skew in 83 files and the same 1218/28 split. Its native LAPACK is Fortran-ABI and column-major only: **it has no optimised row-major LAPACKE path.** Its copy of `lapacke_dgesdd_work.c` has `LAPACKE_lsame( jobz, 'o' && m >=n)`, an operator-precedence slip the reference has fixed; it only weakens the `ldvt` check for `jobz='O'`.
- **oneMKL** documents `matrix_layout` as the first argument, with `lda` the major dimension, and its row-major LAPACKE samples simply pass `LAPACK_ROW_MAJOR`. Its DPC++ LAPACK API does not support row-major at all. No document describes a native, transpose-free row-major implementation.
- **A LAPACKE built from reference LAPACKE over Accelerate** pays the transpose on every row-major call, like any netlib-derived LAPACKE.

## Conclusion

- **Parity policy has to be explicit.** In-place transposition gives same-call, bitwise results for every square routine with no malloc. The exact-arithmetic tricks (`potrf`, `geqrf`, `orgqr`/`ungqr`, the solvers through right-side `trsm`) are truly copy-free. The gauge-changing ones (`gesdd`, the `syevd`/`heevd` `jobz='V'` `uplo` flip) change vector signs or phases. A sensible default is exact-arithmetic tricks on, in-place transposition for square routines with no trick, gauge-changing tricks opt-in, and netlib's malloc and copy kept for rectangular `getrf` and `gesdd`.
- **Cost model.** In-place transposition moves the same O(n²) data as netlib's copy in and out; it removes the `malloc`, the extra n² footprint and the cache pollution, not the bandwidth, so it wants a cache-blocked swap. Only the algebraic re-expressions remove the O(n²) pass. The high-level wrappers' workspace allocation is separate.
- **Error mapping.** A re-expressed call reaches a different Fortran routine or argument order (`gelqf` for `geqrf`, swapped `ldu`/`ldvt`), so an Adapter must run LAPACKE's row-major argument checks itself, so that Fortran never sees an illegal argument, and translate `info`, or `xerbla` would name the wrong routine and parameter. Positive `info` values keep their meaning: `potrf`'s failing minor is the same under the flip, and `gesdd` still reports convergence failure.
- **In-place transposition must be undone on every exit**, including `info > 0`, and needs the matrix writable; every argument it touches in the linked call pattern is in/out or out-only.
- **Complex fix-ups are O(n):** `conj(tau)` after `?gelqf` and before `?unglq` (in a temporary). `potrf`, `gesdd` and the `heevd` `jobz='N'` flip need none.

## Limits

- **One provider on Linux:** OpenBLAS's Fortran LAPACK. The bitwise in-place results and the trick deviations were later reproduced on Accelerate by running this checker, outside BLASius, on GitHub-hosted macOS arm64 runners (bitwise for the in-place path, and the tricks within 554 eps; see [macOS arm64 smoke test of provider assumptions](macos-arm64-smoke.md)). Other providers were not run.
- **Not run:** s and c precision (the algebra is the same as d and z); the extensions the same reasoning covers: `?potri`, `?lauum` and packed `?pptrf` (flip `uplo`), `?gelqf`↔`?geqrf`, `?gerqf`↔`?geqlf`, `?ormqr`↔`?ormlq` with `side`/`trans` remapped, and `?syev`/`?heev`/`?syevr`.
- **oneMKL's row-major internals** are unknown: it is closed source and no document describes them. Benchmarking its row-major against column-major calls would show whether it transposes. The statement about its documentation rests on search-engine summaries of Intel's pages, not on the pages themselves.
- Whether users of the linked call pattern accept the gauge differences of `gesdd` and `syevd`/`heevd` `jobz='V'` is outside this study.

## Used by

- [ADR 0008: a Gap is served by the Baseline provider](../adr/0008-a-gap-is-served-by-the-baseline-provider.md), for the row-major transpose cost of the LAPACKE Adapter
- [Usage: configuration from C](../API_C.md#configuration-from-c-blasiusblasius_configh), the `row_major` field (`exact` and `fast`)
- [macOS arm64 smoke test of provider assumptions](macos-arm64-smoke.md), which repeats the checks on Accelerate
