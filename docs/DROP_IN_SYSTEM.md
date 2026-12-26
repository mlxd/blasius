<!-- SPDX-License-Identifier: Apache-2.0 -->
# Programs that use the system's BLAS, without a rebuild

This page is for a program that uses the BLAS and LAPACK of your Linux distribution, such as Octave or
the distribution's NumPy, and for [Julia](#julia). Such a program finds the two by file name:
`libblas.so.3`, `liblapack.so.3`. BLASius has libraries with those names. Put their directory first and
the program calls BLASius:

```sh
LD_LIBRARY_PATH=<prefix>/lib/blasius/dropin octave
```

With the wheel, the directory is inside the package:

```sh
LD_LIBRARY_PATH=$(python -c 'import blasius; print(blasius.get_lib_dir())')/blasius/dropin octave
```

`<prefix>` is where you installed BLASius. On Fedora and some other distributions, `lib` is `lib64`.

It needs Linux on x86_64 or aarch64. The program and the system stay as they are. The calls go to
the Shipped baseline until you choose another provider, as for any program that uses BLASius:

```sh
export BLASIUS_DENSE_ALL_PROVIDER=mkl
```

`BLASIUS_LOG=info` shows on standard error which library serves the program.

For the NumPy and SciPy wheels from PyPI, which look for other names, see [DROP_IN.md](DROP_IN.md).

## The libraries

| File | Names | Integers | Who uses them |
|------|-------|----------|---------------|
| `libblas.so.3`, `libcblas.so.3`, `liblapack.so.3`, `liblapacke.so.3` | `dgemm_`, `cblas_dgemm`, `LAPACKE_dgesv` | 32-bit | most programs |
| `libblas64.so.3`, … | the same names | 64-bit | programs built for the 64-bit packages of Debian or Arch |
| `libblas64_.so.3`, … | `dgemm_64_`, `cblas_dgemm64_`, `LAPACKE_dgesv64_` | 64-bit | programs built for Fedora's 64-bit packages, and Julia |

`libblas` has the CBLAS names too, as Debian's does. Each library brings the ones below it, so
`liblapacke` alone brings all four.

They are in a directory of their own, where neither the loader nor a linker looks, and no BLASius
command or import adds it. Every program started with `LD_LIBRARY_PATH` set this way uses them, and
so do its child processes: set it for one command, not for a login session.

## Julia

Julia calls BLAS through its own switch, libblastrampoline. Give it the library with Julia's names:

```julia
using LinearAlgebra
BLAS.lbt_forward("<prefix>/lib/blasius/dropin/liblapacke64_.so.3")
```

For every session, put the two lines in `~/.julia/config/startup.jl`. `BLAS.get_config()` then lists
`liblapacke64_.so.3` after Julia's OpenBLAS, and `BLASIUS_LOG=info julia` shows which library serves
the calls. The provider is the one for 64-bit integers:

```sh
BLASIUS_DENSE_ILP64_PROVIDER=mkl julia
```

- Julia's own OpenBLAS keeps the few routines BLASius lacks ([Limits](#limits)), `axpby!` for one.
  With `clear=true` nothing serves them: Julia prints `Error: no BLAS/LAPACK library loaded for
  daxpby_64_()` and goes on with a wrong result. Leave it out.
- Set BLASius's thread count with `BLASIUS_THREADS`. `BLAS.set_num_threads` reaches only Julia's
  OpenBLAS.
- `LBT_DEFAULT_LIBS` doesn't work here: `LinearAlgebra` puts its OpenBLAS in place when it loads.
- `LD_LIBRARY_PATH` isn't needed, and changes nothing for Julia itself.

## A program that ignores `LD_LIBRARY_PATH`

A program built with a fixed library path (`DT_RPATH`), as packages from conda are, looks there
first. Preload the libraries instead:

```sh
LD_PRELOAD=<prefix>/lib/blasius/dropin/liblapacke.so.3 python app.py
```

Not for NumPy or PyTorch from PyPI: see the first two [limits](#limits).

Neither variable has an effect on a setuid program: the loader ignores both.

## Limits

- **Don't preload under NumPy from PyPI.** With `liblapack.so.3` or `liblapacke.so.3` preloaded,
  `numpy.linalg.svd`, `qr`, `eig` and `eigh` end the program: `cannot dispatch 'dlarf1f'`. The OpenBLAS
  in that wheel calls LAPACK helpers that the Shipped baseline does not export. Use
  [`import blasius.dropin`](DROP_IN.md) instead.
- **Don't preload under a program built for Intel's Fortran convention,** such as PyTorch from PyPI on
  x86_64. Its complex dot products (`cdotc_`, `cdotu_`, `zdotc_`, `zdotu_`) then give a wrong result
  with no error; in PyTorch it is 0. Such a program expects the result through a hidden first argument,
  and BLASius returns it [the way gfortran does](API_FORTRAN.md#calling-from-fortran).
- **A name BLASius doesn't have.** The program ends at that call with the loader's message,
  `symbol lookup error: … undefined symbol: dgegs_`. One that binds all its names at the start
  (`-z now`) ends there. Under `LD_PRELOAD` the original library serves the call instead. The
  names missing are:
  - LAPACK routines that LAPACK itself has deprecated (`dgegs`, `dgegv`, `dgelsx`, `dgeqpf`,
    `dggsvd`, `dggsvp`, `dlatzm`, `dtzrqf` and their other types), the helpers `dlamc3` and
    `dladiv1`, and in LAPACKE the `_nancheck` and `_trans` helpers;
  - `cblas_dgemmtr`, `cblas_crotg`, `cblas_zrotg`, `cblas_csrot`, `cblas_zdrot`, `cblas_scabs1`,
    `cblas_dcabs1` and `cblas_xerbla`, and their other types;
  - what one library adds to the standard, such as OpenBLAS's `daxpby_`, `domatcopy_` and
    `openblas_set_num_threads`.
- **Illegal arguments.** The provider reports them in its own words. A program's own `XERBLA` is
  not called.
- **Threads.** Use `BLASIUS_THREADS`. `OPENBLAS_NUM_THREADS` and `MKL_NUM_THREADS` reach only a
  provider that reads them. threadpoolctl doesn't know these libraries, and lists only the
  provider behind them, if it knows that; `import blasius` adds BLASius to its list.
- **The provider can't be one that needs `libblas.so.3` itself.** It would find the drop-in library
  and call BLASius, so BLASius refuses it with status `unsupported`. Reference LAPACK as
  distributions build it is one: name a complete library instead, such as OpenBLAS.
- **One integer width per process** for the plain names. `libblas.so.3` and `libblas64.so.3` have
  the same names, and in a process with both, the first one loaded serves every call.
- **Use the directory where it is.** The libraries find `libblasius` by their own place, so a copy
  or a symbolic link somewhere else doesn't work.

[ADR 0018](adr/0018-plain-name-drop-in-libraries-have-their-own-directory.md) has the reasons.
