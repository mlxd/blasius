# C++

Say you're choosing a BLAS for your C++ program, and you'd like to try a few on your own problem before you
commit to one. You could build it once for each of them. Or you could build it once, and have the program
itself go from one library to the next while it's running, which is what we'll do here.

## What we'll build

We'll take 400 noisy measurements, recover the curve behind them, and print it with error bars at five
new places. If you'd like to see that as a picture first, it's on [Start here](index.md). Then we'll do it
again on every library you name.

You'll need a C++20 compiler that has `<format>`: GCC 13 or newer, Clang 17 or newer, or the one in
Apple's command line tools. Any Linux distribution will do, or a Mac with macOS 15 or newer. The quickest
way to get BLASius is its package on PyPI, which has the headers and the libraries in it, so you'll also
want Python 3.12 or newer. Your program won't need it to run.

```sh
python3 -m venv tutorial
. tutorial/bin/activate
pip install blasius
```

If you don't have Python, you can [unpack the same package by hand](rust.md#without-python). And if you'd
rather build BLASius yourself, [Using BLASius](../USAGE.md#build-and-install) shows you how.

## Get it running

Here's the whole program. Save it as `gaussian_process.cpp`:

```{literalinclude} ../../examples/tutorials/cpp/gaussian_process.cpp
:language: cpp
:start-at: "#include <cmath>"
```

Now we ask the package where it put everything, and compile:

```sh
lib="$(python -c 'import blasius; print(blasius.get_lib_dir())')"
include="$(python -c 'import blasius; print(blasius.get_include_dir())')"
c++ -std=c++20 gaussian_process.cpp -I"$include" -L"$lib" -Wl,-rpath,"$lib" -lblasius -o gaussian_process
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

The work is in `print_curve`. `LAPACKE_dpotrf` factorises our matrix into a triangle, `cblas_dtrsv` uses
that to get the weights, `cblas_dgemv` turns those into the curve, and `cblas_dtrsm` gets us the error
bars. They're the standard C names, and `<blasius/blasius.hpp>` points each of them at BLASius.

That header also has a small C++ interface to BLASius itself, and there's nothing extra to link for it. We
use it to find out which library did the work, since you can't tell from the numbers:

```{literalinclude} ../../examples/tutorials/cpp/gaussian_process.cpp
:language: cpp
:start-at: "std::string provider()"
:end-before: "// Switches to"
```

BLASius itself won't throw anything at you. You get back a `blasius::expected`, which holds either your
answer or the reason there isn't one, and it's up to you what to do about that. We went for an exception.

## Try a different library

We haven't picked a library yet, so that was the OpenBLAS we ship. You'll need a second one to switch to,
and pip can get you the OpenBLAS build that NumPy and SciPy use:

```sh
pip install scipy-openblas32
openblas="$(python -c 'import scipy_openblas32 as b; print(b.get_lib_dir(), b.get_library(fullname=True), sep="/")')"
./gaussian_process "$openblas,prefix=scipy_"
```

```text
     x   sin(x)    curve  error bar
0.5000   0.4794   0.4748     0.0423
2.5000   0.5985   0.5990     0.0371
5.0000  -0.9589  -0.9588     0.0369
7.5000   0.9380   0.9383     0.0371
9.5000  -0.0752  -0.0779     0.0423
BLASius used libblasius_openblas_lp64.so
     x   sin(x)    curve  error bar
0.5000   0.4794   0.4748     0.0423
2.5000   0.5985   0.5990     0.0371
5.0000  -0.9589  -0.9588     0.0369
7.5000   0.9380   0.9383     0.0371
9.5000  -0.0752  -0.0779     0.0423
BLASius used libscipy_openblas.so
```

Same program, same run, two libraries. The second one we named by its path, and since it puts `scipy_` in
front of all its function names, we had to say that too. Libraries that BLASius knows are easier. **On a
Mac** you already have Apple's Accelerate, and a word will do:

```sh
./gaussian_process accelerate
```

On Linux, `mkl` is Intel oneMKL, and `openblas` is the one from your distribution. The one from Debian and
Ubuntu has no LAPACKE, so there you'll see a message that `LAPACKE_dpotrf` ran on the OpenBLAS we ship, and
everything else runs on theirs.

It's `switch_to` that makes the change:

```{literalinclude} ../../examples/tutorials/cpp/gaussian_process.cpp
:language: cpp
:start-at: "void switch_to"
:end-before: "} // namespace"
```

`parse` reads the text, and `set_provider` loads the new library before it lets go of the old one. So if
the new one turns out to be missing, you get an error back and BLASius carries on with what it had. The
`dense_lp64` says which calls we mean: the ones on ordinary matrices, with 32-bit integers for the sizes.

## Leave the choice to somebody else

You don't have to write any of that to have a choice. Whoever starts your program can make it for you, with
an environment variable:

```sh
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

If your program does call `set_provider`, that wins over the variable. For a library that only wants to
suggest something, `default_provider` is the polite version, and anybody can overrule it.

## Build it with CMake

For anything bigger than one file you'll want a build system, and the package is ready for CMake 3.24 or
newer (`pip install cmake` gets you one). Save this as `CMakeLists.txt`:

```{literalinclude} ../../examples/tutorials/cpp/CMakeLists.txt
:language: cmake
:start-at: cmake_minimum_required
```

```sh
cmake -B build -DBLASius_DIR="$(python -c 'import blasius; print(blasius.get_cmake_dir())')"
cmake --build build
./build/gaussian_process
```

## Where to go from here

- **Try it on your own problem.** Put your code in the place of `print_curve`, time it, and name the
  libraries you're curious about.
- **See what else the header has.** The [C++ interface](../API_CXX.md) shows you how to set the number of
  threads, send BLASius's messages to your own log, and find out why it picked what it picked.
- **Make your choice stick.** Put it in a
  [configuration file](../CONFIGURATION.md#where-the-configuration-file-is), and nobody has to type it.
- **Use another build system.** [Using BLASius in your build](../CONSUMING.md) covers meson and pkg-config.
