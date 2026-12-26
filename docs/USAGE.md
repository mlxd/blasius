# Using BLASius

This page takes you from a clone to a first BLAS call, and then to a call on a provider you
chose. Each step links to the page with the details.

BLASius is one library, `libblasius`, that your program links in place of a BLAS. It passes each
call on to a **provider**: a real BLAS library, such as OpenBLAS or oneMKL. You can change the
provider when you start the program, or while it runs. With no setting at all, BLASius uses the
**Shipped baseline**, an OpenBLAS that it builds and installs beside itself.

## What you need

- CMake 3.24 or newer.
- A C compiler and a C++20 compiler. gcc and clang are tested.
- Python 3.9 or newer, which generates part of the source. The installed library does not need it.
- On Linux, a Fortran compiler. The default is LLVM Flang 20 or newer; see
  [the Fortran compiler](#the-fortran-compiler).
- A network connection for the first build, or [two archives you downloaded before](BUILDING.md#building-offline).

BLASius is tested on Linux x86_64 and on macOS 15 on an Intel Mac. [What differs on
macOS](ADOPTING.md#10-macos) has its own list.

## Build and install

```sh
git clone https://github.com/mlxd/blasius.git
cd blasius
cmake -B build
cmake --build build -j8
cmake --install build --prefix "$HOME/blasius"
```

The first build takes a while, because it compiles OpenBLAS for both index widths.
[BUILDING.md](BUILDING.md) has the options.

### The Fortran compiler

On Linux, BLASius builds LAPACK from its Fortran source. The default compiler, LLVM Flang, must be
on your `PATH` as `flang` or `flang-new`. [BUILDING.md](BUILDING.md#the-fortran-compiler) lists
the package for each distribution, and what to do if you can't use Flang. macOS needs no Fortran
compiler.

## Make a first call

Save this as `first.c`:

```c
#include <blasius/blasius.h>
#include <stdio.h>

int main(void) {
    double x[] = {1, 2, 3}, y[] = {4, 5, 6};
    printf("x . y = %g\n", cblas_ddot(3, x, 1, y, 1));

    double a[] = {2, 1, 1, 3}, b[] = {3, 5};
    int    ipiv[2];
    int    info = LAPACKE_dgesv(101 /* row-major */, 2, 1, a, 2, ipiv, b, 1);
    printf("info = %d, solution = %g %g\n", info, b[0], b[1]);
    return info;
}
```

Save this as `CMakeLists.txt` beside it:

```cmake
cmake_minimum_required(VERSION 3.24)
project(first LANGUAGES C)
find_package(BLASius 0.1 REQUIRED)
add_executable(first first.c)
target_link_libraries(first PRIVATE BLASius::blasius)
```

Build and run it:

```sh
cmake -B build -DCMAKE_PREFIX_PATH="$HOME/blasius"
cmake --build build
./build/first
```

```text
x . y = 32
info = 0, solution = 0.8 1.4
```

You wrote the standard CBLAS and LAPACKE names. The header makes your program refer to
`blasius_cblas_ddot`, so no other library in the process can take the call. No call to start or
stop BLASius is needed.

To build with meson or plain pkg-config, to build BLASius inside your own project, or to keep a
stock `cblas.h`, see [CONSUMING.md](CONSUMING.md).

### 64-bit integers

Every routine also exists with 64-bit integers, under a name that ends in `_64`:

```c
double d = cblas_ddot_64(3, x, 1, y, 1);
```

To give the plain names 64-bit integers instead, define `BLASIUS_ILP64` before the include. The
two widths are independent, and each has its own provider.

## Choose a provider

Name one in the environment:

```sh
BLASIUS_DENSE_PROVIDER=openblas ./build/first     # the OpenBLAS of this system
BLASIUS_DENSE_PROVIDER=mkl ./build/first          # oneMKL, on Linux x86_64
BLASIUS_DENSE_PROVIDER=accelerate ./build/first   # Apple Accelerate, on macOS
BLASIUS_DENSE_PROVIDER=/opt/lib/libfoo.so ./build/first
```

If BLASius can't use the one you named, it logs a warning and uses the Shipped baseline. To see
what a program gets on this machine, and why:

```sh
BLASIUS_DENSE_PROVIDER=mkl "$HOME/blasius/bin/blasius" info
BLASIUS_LOG=info ./build/first
```

You can also set the provider in a file or in code, and change it while the program runs:

```c
blasius_provider_spec mkl = {0};
mkl.name = "mkl";
blasius_status st = blasius_set_provider(BLASIUS_DENSE_LP64, &mkl);
```

[CONFIGURATION.md](CONFIGURATION.md) has the order in which these settings win, all the variables,
the configuration file and the thread count. [PROVIDERS.md](PROVIDERS.md) lists the providers.

## Where to go next

| You want to | Read |
|---|---|
| Build offline, or change a CMake option | [BUILDING.md](BUILDING.md) |
| Use BLASius from CMake, meson, pkg-config or code with a stock header | [CONSUMING.md](CONSUMING.md) |
| Choose providers, set threads, write a configuration file | [CONFIGURATION.md](CONFIGURATION.md) |
| Configure and inspect BLASius from code | [C](API_C.md), [C++](API_CXX.md), [Python](API_PYTHON.md), [Fortran](API_FORTRAN.md) |
| Call sparse routines | [SPARSE.md](SPARSE.md) |
| Run on an NVIDIA GPU | [GPU.md](GPU.md) |
| Know what happens when a routine or a provider is missing | [FAILURES.md](FAILURES.md) |
| Link a provider statically into your program | [STATIC_LINKING.md](STATIC_LINKING.md) |
| Serve NumPy and SciPy, or Octave and Julia, without a rebuild | [DROP_IN.md](DROP_IN.md), [DROP_IN_SYSTEM.md](DROP_IN_SYSTEM.md) |
| Move an existing package to BLASius | [ADOPTING.md](ADOPTING.md) |
