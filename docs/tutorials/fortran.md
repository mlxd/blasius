# Fortran

Your Fortran code calls `dpotrf` and `dgemm`, and has done for years. You'd like to run it on a different
BLAS without relinking it each time, and without touching those calls. That's all we'll do here: the calls
stay as they are, we link BLASius in the place of your BLAS, and you pick the library when you start the
program.

## What we'll build

We'll take 400 noisy measurements, recover the curve behind them, and print it with error bars at five
new places. If you'd like to see that as a picture first, it's on [Start here](index.md).

You'll need a Fortran compiler, and we use LLVM Flang, 20 or newer. Most Linux distributions have a package
for it, and so does Homebrew; [here's what it's called](../BUILDING.md#the-fortran-compiler). If yours
installs it as `flang-20` or `flang-new`, use that name where we write `flang`. We've run this page on
Linux only so far. BLASius has the Fortran names on macOS 15 and newer as well, so the same commands should
work on your Mac.

The quickest way to get BLASius is its package on PyPI, which has the libraries in it, so you'll also want
Python 3.12 or newer. Your program won't need it to run.

```sh
python3 -m venv tutorial
. tutorial/bin/activate
pip install blasius
```

If you don't have Python, you can [unpack the same package by hand](rust.md#without-python). And if you'd
rather build BLASius yourself, [Using BLASius](../USAGE.md#build-and-install) shows you how.

## Get it running

Here's the whole program. Save it as `gaussian_process.f90`:

```{literalinclude} ../../examples/tutorials/fortran/gaussian_process.f90
:language: fortran
:start-at: "program gaussian_process"
```

Now we ask the package where it put everything, and compile:

```sh
lib="$(python -c 'import blasius; print(blasius.get_lib_dir())')"
modules="$lib/../share/blasius/fortran"
flang "$modules/blasius_config.f90" gaussian_process.f90 -L"$lib" -Wl,-rpath,"$lib" -lblasius_fortran -lblasius -o gaussian_process
./gaussian_process
```

```text
     x   sin(x)    curve  error bar
0.5000   0.4794   0.4748     0.0423
2.5000   0.5985   0.5990     0.0371
5.0000  -0.9589  -0.9588     0.0369
7.5000   0.9380   0.9383     0.0371
9.5000  -0.0752  -0.0779     0.0423
BLASius used libblasius_openblas_lp64.so
```

The `-rpath` option is what lets your program find BLASius when it starts, by noting down the folder it's
in.

If you can't use Flang, gfortran works too, as an opt-in: put `gfortran` where we write `flang`, and leave
the rest as it is. Your program will then need gfortran's own library wherever you run it.

## What just happened

We made up the measurements ourselves, as a sine wave with a small, fast wobble on top, so you can check
the curve against the right answer in the `sin(x)` column. It's within its error bar on every line.

Most of the work happens in three routines:

- `dpotrf` factorises our matrix `k` into a triangle, in place.
- `dtrsm` uses that triangle to get the weights, and then again for the error bars.
- `dgemv` multiplies by the weights, and that's our curve.

There's nothing of ours in those calls. They end up at BLASius because of `-lblasius_fortran`, a small
library that has all the usual BLAS and LAPACK names in it. So for a program you already have, that's the
whole job: put `-lblasius_fortran -lblasius` where you had `-llapack -lblas`.

You can't tell from the numbers which library did the work, so at the end our program asks. That's what we
needed the module `blasius_config` for. One Fortran compiler can't read a module that another one compiled,
which is why you get it as source, and why it's on our command line.

## Try a different library

We haven't picked a library yet, so that was the OpenBLAS we ship. You'll need a second one to switch to,
and pip can get you the OpenBLAS build that NumPy and SciPy use:

```sh
pip install scipy-openblas32
openblas="$(python -c 'import scipy_openblas32 as b; print(b.get_lib_dir(), b.get_library(fullname=True), sep="/")')"
BLASIUS_DENSE_PROVIDER="$openblas,prefix=scipy_" ./gaussian_process
```

```text
     x   sin(x)    curve  error bar
0.5000   0.4794   0.4748     0.0423
2.5000   0.5985   0.5990     0.0371
5.0000  -0.9589  -0.9588     0.0369
7.5000   0.9380   0.9383     0.0371
9.5000  -0.0752  -0.0779     0.0423
BLASius used libscipy_openblas.so
```

We didn't compile anything again, and because the variable only applies to that one command, your next run
is back to where we started.

That's how you name any library that BLASius doesn't know: by its path. This one also puts `scipy_` in
front of all its routine names, so we have to say that too. For the ones it does know, a word will do:
`openblas` is the one from your Linux distribution, `mkl` is Intel oneMKL, and on a Mac `accelerate` is the
library that Apple ships. The `openblas` from Debian and Ubuntu comes with a message that it `serves no
LAPACKE`, which you can ignore, as that part is for C programs.

And if you name a library we can't find? You'll get a message that it `could not be used`, and your
program carries on with the OpenBLAS we ship.

## Build it with CMake

For anything bigger than one file you'll want a build system, and the package is ready for CMake 3.24 or
newer (`pip install cmake` gets you one). Save this as `CMakeLists.txt`:

```{literalinclude} ../../examples/tutorials/fortran/CMakeLists.txt
:language: cmake
:start-at: cmake_minimum_required
```

```sh
cmake -B build -DCMAKE_Fortran_COMPILER=flang -DBLASius_DIR="$(python -c 'import blasius; print(blasius.get_cmake_dir())')"
cmake --build build
./build/gaussian_process
```

`blasius_add_fortran_modules` compiles our modules with your compiler, and `BLASius::fortran` is the library
with the usual names.

## Where to go from here

- **Try it on your own program.** Change its link line, start it with `BLASIUS_LOG=info`, and it'll tell you
  which library it opened. You don't need the module for that.
- **Do you compile with `-fdefault-integer-8`?** Then link `-lblasius_fortran64` instead, and pick the
  library with `BLASIUS_DENSE_ILP64_PROVIDER`.
- **Write less.** With `use blasius` you can say `call gemm(a, b, c)` and leave out all the sizes. The
  [Fortran interface](../API_FORTRAN.md#the-fortran-modules) has the list, and shows you how to change
  library from inside your program.
- **Make your choice stick.** Put it in a
  [configuration file](../CONFIGURATION.md#where-the-configuration-file-is), and you can stop typing the
  variable.
