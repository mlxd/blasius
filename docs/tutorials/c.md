# C

You've got a C program that needs some linear algebra, and you'd rather not settle today which BLAS it
runs on, on every machine it'll ever see. With BLASius you make the CBLAS and LAPACKE calls you already
know, compile once, and pick the library when you start the program.

## What we'll build

We'll take 400 noisy measurements, recover the curve behind them, and print it with error bars at five
new places. If you'd like to see that as a picture first, it's on [Start here](index.md).

You'll need a C compiler and Python 3.12 or newer, on any Linux distribution or on a Mac with macOS 15 or
newer. Python is only there to fetch BLASius for us: its package on PyPI has the header and the libraries
in it, so there's nothing to build first, and your program won't need Python to run.

```sh
python3 -m venv tutorial
. tutorial/bin/activate
pip install blasius
```

If you don't have Python, you can [unpack the same package by hand](rust.md#without-python). And if you'd
rather build BLASius yourself, [Using BLASius](../USAGE.md#build-and-install) shows you how.

## Get it running

Here's the whole program. Save it as `gaussian_process.c`:

```{literalinclude} ../../examples/tutorials/c/gaussian_process.c
:language: c
:start-at: "#include <math.h>"
```

Now we ask the package where it put everything, and compile:

```sh
lib="$(python -c 'import blasius; print(blasius.get_lib_dir())')"
include="$(python -c 'import blasius; print(blasius.get_include_dir())')"
cc gaussian_process.c -I"$include" -L"$lib" -Wl,-rpath,"$lib" -lblasius -lm -o gaussian_process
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

On a Mac, that last name ends in `.dylib`. The `-rpath` option is what lets your program find BLASius when
it starts, by noting down the folder it's in.

## What just happened

We made up the measurements ourselves, as a sine wave with a small, fast wobble on top, so you can check
the curve against the right answer in the `sin(x)` column. It's within its error bar on every line.

Five calls do the heavy lifting:

- `LAPACKE_dpotrf` factorises our matrix `k` into a triangle, in place.
- `cblas_dtrsv` uses that triangle, twice, to get the weights.
- `cblas_dgemv` multiplies by the weights, and that's our curve.
- `cblas_dtrsm` and `cblas_ddot` get us the error bars.

Those are the standard names with the standard arguments, so you can bring code you already have. What's
different is the header: `<blasius/blasius.h>` declares them all, and points each one at BLASius. If
something else in your program brings its own BLAS, the two won't pick up each other's calls.

You can't tell from the numbers which library did the work, so `print_provider` asks. We haven't picked one
yet, so it's the OpenBLAS we ship.

## Try a different library

You'll need a second library to switch to. **On a Mac** you already have one, Apple's Accelerate:

```sh
BLASIUS_DENSE_PROVIDER=accelerate ./gaussian_process
```

The table stays the same, and the last line is now `BLASius used Accelerate`. We didn't compile anything
again, and because the variable only applies to that one command, your next run is back to where we started.

**On Linux**, or if you'd like another one on your Mac, pip can get you the OpenBLAS build that NumPy and
SciPy use:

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

That's how you name any library that BLASius doesn't know: by its path. This one also puts `scipy_` in
front of all its function names, so we have to say that too. For the ones it does know, a word will do:
`mkl` is Intel oneMKL, and `openblas` is the one from your Linux distribution. The one from Debian and
Ubuntu has no LAPACKE, so there you'll see a message that `LAPACKE_dpotrf` ran on the OpenBLAS we ship, and
everything else runs on theirs.

And if you name a library we can't find? You'll get a message that it `could not be used`, and your
program carries on with the OpenBLAS we ship.

## Build it with CMake

For anything bigger than one file you'll want a build system, and the package is ready for CMake 3.24 or
newer (`pip install cmake` gets you one). Save this as `CMakeLists.txt`:

```{literalinclude} ../../examples/tutorials/c/CMakeLists.txt
:language: cmake
:start-at: cmake_minimum_required
```

```sh
cmake -B build -DBLASius_DIR="$(python -c 'import blasius; print(blasius.get_cmake_dir())')"
cmake --build build
./build/gaussian_process
```

You get the same output as [before](#get-it-running). We have files for pkg-config as well, and
[Using BLASius in your build](../CONSUMING.md) has the details for those and for meson.

## Where to go from here

- **Push the curve past the data.** Ask for it at 11 or 12, where we have no measurements, and watch the
  error bars grow.
- **Bring your own code.** If it includes a plain `cblas.h`, you don't even have to change that:
  [link one more library](../CONSUMING.md#linking-the-standard-names) instead.
- **Pick the library in your program.** `blasius_set_provider` does what the variable does, and you can
  call it [while the program is running](../API_C.md#change-the-provider-while-the-program-runs).
- **Make your choice stick.** Put it in a
  [configuration file](../CONFIGURATION.md#where-the-configuration-file-is), and you can stop typing the
  variable.
- **Ship it.** Your program needs BLASius beside it on the other machine too, and
  [Adopting BLASius](../ADOPTING.md) goes through that.
