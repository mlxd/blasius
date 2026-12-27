# Tutorial and demo programs: C, C++, Fortran and Rust

The tutorial programs all solve the same problem, Gaussian process regression: a smooth curve with error
bars through 400 noisy points. So you can read them side by side. The demo at the end has a problem of its
own.

## C

It calls CBLAS and LAPACKE through `<blasius/blasius.h>`, then asks BLASius which library did the
work. Build it with one compiler command or with CMake. [C](../tutorials/c.md) goes through it step by
step.

### `gaussian_process.c`

```{literalinclude} ../../examples/tutorials/c/gaussian_process.c
:language: c
```

### `CMakeLists.txt`

```{literalinclude} ../../examples/tutorials/c/CMakeLists.txt
:language: cmake
```

## C++

The same calls through `<blasius/blasius.hpp>`, whose C++ interface also changes the library while the
program runs. [C++](../tutorials/cpp.md) goes through it step by step.

### `gaussian_process.cpp`

```{literalinclude} ../../examples/tutorials/cpp/gaussian_process.cpp
:language: cpp
```

### `CMakeLists.txt`

```{literalinclude} ../../examples/tutorials/cpp/CMakeLists.txt
:language: cmake
```

## Fortran

Calls to `dpotrf`, `dtrsm` and `dgemv` by their usual names, and one to the module `blasius_config`, which
says which library did the work. [Fortran](../tutorials/fortran.md) goes through it step by step.

### `gaussian_process.f90`

```{literalinclude} ../../examples/tutorials/fortran/gaussian_process.f90
:language: fortran
```

### `CMakeLists.txt`

```{literalinclude} ../../examples/tutorials/fortran/CMakeLists.txt
:language: cmake
```

## Rust

Plain `ndarray` and `ndarray-linalg`, linked to BLASius by `build.rs`. You choose where BLASius comes
from: an installed one, where no Python runs, or the Python wheel. [Rust](../tutorials/rust.md) goes
through it step by step.

### `src/main.rs`

```{literalinclude} ../../examples/tutorials/rust/src/main.rs
:language: rust
```

### `build.rs`

```{literalinclude} ../../examples/tutorials/rust/build.rs
:language: rust
```

### `Cargo.toml`

```{literalinclude} ../../examples/tutorials/rust/Cargo.toml
:language: toml
```

`Cargo.lock` beside it has the exact version of every crate. It starts like this:

```{literalinclude} ../../examples/tutorials/rust/Cargo.lock
:language: toml
:lines: 1-12
```

## A library for each step

This one finds the few patterns behind a large table of measurements. It times
each of its steps on every library it can find, and then the whole job with a change of library in between.
[A library for each step](../tutorials/library-per-step.md) shows how that went, and how to try it yourself.

### `fastest_per_step.c`

```{literalinclude} ../../examples/demos/fastest_per_step.c
:language: c
```

### `CMakeLists.txt`

```{literalinclude} ../../examples/demos/CMakeLists.txt
:language: cmake
```
