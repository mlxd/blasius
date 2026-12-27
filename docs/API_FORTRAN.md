# Fortran interface

| Your program | Use |
|---|---|
| Already calls `dgemm` or `dgesv`, and is not to be changed | [Calling from Fortran](#calling-from-fortran): link one more library |
| Is new, or is to choose its provider | [The Fortran modules](#the-fortran-modules): `use blasius` |

Both work on Linux and macOS, on x86_64 and aarch64 (not yet run on Apple Silicon).

## Calling from Fortran

Link one more target:

```cmake
target_link_libraries(my_fortran_app PRIVATE BLASius::fortran)
```

```sh
flang app.f90 $(pkg-config --libs blasius-fortran) -o app     # or gfortran
BLASIUS_DENSE_PROVIDER=mkl ./app
```

Its `call dgemm(...)` and `call dgesv(...)` then go through dispatch: to the same Active provider
as `cblas_dgemm`, with the same Swap, Gaps and thread control. The 2089 names are those of
the reference BLAS and LAPACK 3.12.1, without its deprecated routines and those that need XBLAS.

| Integers | Compile with | Link | The call reaches |
|----------|--------------|------|------------------|
| 32-bit (the default) | nothing special | `BLASius::fortran` (`blasius-fortran`) | `blasius_dgemm_` |
| 64-bit | `-fdefault-integer-8` | `BLASius::fortran64` (`blasius-fortran64`) | `blasius_dgemm_64_` |

Both archives also define the suffixed names (`dgemm_64_`), which always take 64-bit integers.
The names are hidden in the program or library that links the archive, so they cannot take
another library's calls. A provider earlier on the link line wins, as it does over
`BLASius::compat`. `fortran` and `fortran64` cannot share a link, and neither can two archives of
different widths such as `fortran` and `compat64`: CMake rejects it.

**Without the archives,** call the exported names. From C or C++, declare them yourself, with
every argument an address:

```c
double blasius_ddot_(const int* n, const double* x, const int* incx, const double* y, const int* incy);
```

From Fortran, `bind(C, name="blasius_ddot_")` on an interface does the same.

A Fortran compiler also passes the length of each CHARACTER argument, behind all the others. From C you
can leave these out: an option such as `TRANS` is one character long, and BLASius tells the provider
so. Only `xerbla`, `ilaenv`, `ilaenv2stage`, `iparam2stage`, `iparmq` and `lsamen` take longer text and
need the lengths, each a `size_t`. `chla_transtype` returns a CHARACTER, so it takes the address and the
length of its result ahead of its argument:

```c
void blasius_chla_transtype_(char* result, size_t result_len, const int* trans);
```

What to know:

- **COMPLEX functions** (`cdotc`, `cdotu`, `zdotc`, `zdotu`, `cladiv`, `zladiv`) return their result the way gfortran
  and Flang do. Code from a compiler that returns COMPLEX through a hidden argument, such as
  Intel's by default, must not call them.
- **Your own `XERBLA` or `ILAENV` is not called.** A provider reports a bad argument to the
  `XERBLA` it carries and takes its block sizes from its own `ILAENV`, so a program that replaces
  one, as the reference error-exit tests do, sees nothing.
- **Check INFO.** A LAPACK routine that no provider has sets INFO to a reserved negative value and
  returns with its outputs never set; one without INFO, and a BLAS routine, aborts the program. Either
  way BLASius logs an error that names the routine and both providers. To abort always, set
  `BLASIUS_FORTRAN_UNSERVED=abort` ([FAILURES.md](FAILURES.md#unserved-fortran-routines)).
- **The Shipped baseline lacks 28 LAPACK routines**, all auxiliaries that programs seldom call
  themselves: `?laqz0` to `?laqz3`, `slaqz4`, `dlaqz4`, `?larf1f`, `?larf1l`, `sroundup_lwork` and
  `droundup_lwork`. A provider that has them, such as a system OpenBLAS 0.3.34, serves them.
- **Accelerate lacks 20 of the 2089 routines** on macOS 15 ([PROVIDERS.md §5](PROVIDERS.md#5-provider-specific-notes)). The
  Shipped baseline serves half of them; the other half, `?larf1f`, `?larf1l`, `sroundup_lwork` and
  `droundup_lwork`, it lacks too.
- **A provider needs Fortran names of its own.** One with CBLAS only is a Gap for each of these
  routines but the COMPLEX dot products, and the Baseline provider serves it. For a library loaded by path whose C names
  end in `_64`, say how the Fortran ones end: `/opt/lib/libblas64.so,suffix=_64,fortran_suffix=64_`
  finds `cblas_dgemm_64` and `dgemm_64_`.
- **The arguments are those of LAPACK 3.12.1,** also where a provider has more. oneMKL's `?lasyf_aa` and
  `?lahef_aa` have an INFO at the end, which LAPACK dropped after 3.7.0. If you call them through BLASius
  with that INFO, they work, but your INFO keeps its old value.
- **`?gemmtr`** is served by the provider's `?gemmt`, the older name of the same routine, when it has one.
- **`blasius_check_names`, coverage, routes and lookups** cover the C names only.

## The Fortran modules

You need a Fortran compiler, preferably LLVM Flang; gfortran is supported too. `use blasius` lets a
Fortran program choose its provider, and call BLAS and LAPACK on whole arrays:

```fortran
program app
  use blasius
  implicit none
  real(kind(1d0)) :: a(3, 3), b(3, 3), c(3, 3), x(3)
  integer :: stat

  call blasius_set_provider(BLASIUS_DENSE_ALL, "shipped-baseline")
  call random_number(a)
  call random_number(b)
  x = matmul(a, [1d0, 2d0, 3d0])
  call gemm(a, b, c)                ! c = a*b
  call gesv(a, x)                   ! solve a*x = b: x becomes 1, 2, 3
  print *, x

  ! Now that BLAS is in use, this is a Swap. With stat, a failure is yours to handle.
  call blasius_set_provider(BLASIUS_DENSE_ALL, "openblas", stat)
  if (stat /= BLASIUS_STATUS_OK) print *, "still on the first one: ", blasius_status_string(stat)
  call gemm(a, b, c, transa="T", alpha=2d0)
end program app
```

```cmake
project(app LANGUAGES Fortran)
find_package(BLASius 0.2 REQUIRED)        # or add_subdirectory(blasius)
blasius_add_fortran_modules(blas)         # compiles the modules into a library named blas
add_executable(app app.f90)
target_link_libraries(app PRIVATE blas)
```

Without CMake, compile the modules with the program, in this order:

```sh
dir=$(pkg-config --variable=fortrandir blasius)
flang $dir/blasius_config.f90 $dir/blasius.f90 app.f90 $(pkg-config --libs blasius) -o app
```

BLASius ships the modules as source, because one compiler can't read another's compiled module.
`libblasius` itself needs no Fortran run-time library.

| Module | What it has |
|--------|-------------|
| `blasius_config` | choosing a provider, Swap, threads and the other settings of [API_C.md](API_C.md), under their C names |
| `blasius` | the calls on whole arrays in the table below, and everything in `blasius_config` |
| `blasius_lp64`, `blasius_ilp64` | all 2089 Fortran names (`dgemm`, `dgesv`) with 32-bit or 64-bit integers, so that the compiler checks your existing calls. Linux and macOS, on x86_64 or aarch64; not in a build [without Reference-LAPACK](BUILDING.md#building-offline) |

**64-bit integers.** Module `blasius` calls the routines whose integers are as wide as your default
`INTEGER`: 32-bit ones, on the Slot `BLASIUS_DENSE_LP64`, unless you compile with
`-fdefault-integer-8`. `blasius_add_fortran_modules(blas64 ILP64)` compiles the modules, and what
links them, that way.

**Errors.** Every subroutine of `blasius_config` and `blasius` takes an optional last argument
`stat`. Without it, a failure stops the program (`error stop`) and names the call. A library should
always pass it. It holds:

- for a setting or a BLAS call, a `BLASIUS_STATUS_` constant. `BLASIUS_STATUS_SHADOWED` and
  `BLASIUS_STATUS_SWAPPED_WITH_BYPASS` are not failures;
- for a LAPACK call, LAPACKE's `info`: positive when the mathematics failed (a singular matrix),
  negative for a bad argument, and `-1` when the shapes of the arrays don't fit together.

**Calls on whole arrays**, each for the four types unless the table says otherwise. Sizes come from
the arrays. Name the optional arguments; they default to `'N'`, `'U'` (`uplo`), `'L'` (`side`),
1 (`alpha`) and 0 (`beta`).

| Call | Computes |
|------|----------|
| `gemm(a, b, c, [transa], [transb], [alpha], [beta])` | `c = alpha*op(a)*op(b) + beta*c` |
| `gemv(a, x, y, [trans], [alpha], [beta])` | `y = alpha*op(a)*x + beta*y` |
| `symm`, `hemm` `(a, b, c, [side], [uplo], [alpha], [beta])` | the same product with a symmetric or Hermitian `a` (`hemm`: complex only) |
| `syrk`, `herk` `(a, c, [uplo], [trans], [alpha], [beta])` | one triangle of `alpha*op(a)*op(a)**T + beta*c`, or `**H` (`herk`: complex only) |
| `trmm`, `trsm` `(a, b, [side], [uplo], [transa], [diag], [alpha])` | the product with a triangular `a`, or the solution, in `b` |
| `gesv(a, b, [ipiv])` | the solution of `a*x = b`, in `b`; `a` becomes its LU factors |
| `getrf(a, ipiv)`, `getrs(a, ipiv, b, [trans])`, `getri(a, ipiv)` | the LU factors, a solution from them, the inverse from them |
| `posv(a, b, [uplo])`, `potrf(a, [uplo])`, `potrs(a, b, [uplo])` | the same for a positive definite `a`, by Cholesky |
| `gels(a, b, [trans])` | least squares; `b` has `max(shape(a))` rows |
| `syev` (real), `heev` (complex) `(a, w, [jobz], [uplo])` | the eigenvalues in `w`; with `jobz='V'` the eigenvectors in `a` |
| `gesdd(a, s, [u], [vt])` | the singular values in `s`, and both sets of vectors |

- In the solvers, `b` is a matrix or a vector.
- A section whose columns are contiguous, such as `a(1:2, :)`, is passed without a copy. Any other
  section, such as `a(1:9:2, :)`, is copied, and copied back when it is a result.
- For any other routine use a width module.

**The width modules** suit Fortran 77 calls:

```fortran
use blasius_lp64, only: dgemm, dgeev
...
call dgemm('N', 'N', 2, 2, 4, 1d0, a(2, 1), lda, b, ldb, 0d0, c, ldc)
```

Name what you use with `only:`. The call reaches `blasius_dgemm_` without `BLASius::fortran`. An
array argument takes an array of any rank or an array element, but not a scalar: declare `work(1)`
for a workspace query. The integers have the module's width whatever your compiler flags are. COMPLEX
functions are bound as C functions, so a compiler that returns COMPLEX in a way of its own can call
them too. The other points under [Calling from Fortran](#calling-from-fortran) apply.

Not in the modules: sparse, the log sink, and the reports and lookups of [API_C.md](API_C.md)
other than `blasius_get_slot_info`. Use the C interface for those.
