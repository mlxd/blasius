# Tutorial programs: C and Rust

Each program here solves the same problem, Gaussian process regression: a smooth curve with error
bars through 400 noisy points. So you can read them side by side.

## C

It calls CBLAS and LAPACKE through `<blasius/blasius.h>`, then asks BLASius which library did the
work. Build it with one compiler command or with CMake.

### `gaussian_process.c`

```{literalinclude} ../../examples/tutorials/c/gaussian_process.c
:language: c
```

### `CMakeLists.txt`

```{literalinclude} ../../examples/tutorials/c/CMakeLists.txt
:language: cmake
```

## Rust

Plain `ndarray` and `ndarray-linalg`, linked to BLASius by `build.rs`. You choose where BLASius comes
from: an installed one, where no Python runs, or the Python wheel.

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
